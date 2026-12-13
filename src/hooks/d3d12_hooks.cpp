#include "hooks/d3d12_hooks.h"
#if NIER_FSR_BENCH
#include "bench/controller.h"
#include "bench/game_state.h"
#include "bench/game_jump.h"
#include "bench/metrics.h"
#include "bench/overlay.h"
#include "bench/screen_pacing.h"
#include "bench/stall_sampler.h"
#endif

#include <windows.h>

#include <cmath>

#include <d3d12.h>
#include <dxgi1_6.h>

#include <atomic>

#include "capture/frame_graph.h"
#include "capture/resource_clock.h"
#include "diag/bench.h"
#include "diag/log.h"
#include "fsr/blur_force.h"
#include "fsr/framegen.h"
#include "fsr/mip_bias.h"
#include "fsr/region.h"
#include "menu/menu.h"
#include "hooks/load_clear.h"
#include "hooks/pad_poll.h"
#include "hooks/state_filter.h"
#include "hooks/time_step.h"
#include "hooks/memory_pool.h"
#include "hooks/spin_fix.h"
#include "hooks/patch.h"
#include "hooks/slots.h"
#include "present/proxy.h"

namespace hooks {
namespace {

namespace slot = hooks::slot;

// Limite le journal si le jeu recrée ses cibles en boucle.
constexpr int kMaxResourceLines = 1500;

using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
using SetNameFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Object*, LPCWSTR);
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                      const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                      const D3D12_CLEAR_VALUE*, REFIID, void**);
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_DESC*, REFIID, void**);
using CreatePlacedFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC*,
                                                   D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*,
                                                      IDXGISwapChain**);
using CreateSwapChainForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND,
                                                             const DXGI_SWAP_CHAIN_DESC1*,
                                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*,
                                                             IDXGISwapChain1**);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

CreateDeviceFn g_create_device = nullptr;
CreateFactoryFn g_create_factory = nullptr;
std::atomic<int> g_resource_lines{0};
std::atomic<unsigned long long> g_frames{0};
std::atomic<ULONGLONG> g_last_report{0};
std::atomic<unsigned long long> g_frames_at_report{0};

HRESULT STDMETHODCALLTYPE set_name_hook(ID3D12Object* object, LPCWSTR name) {
    if (name != nullptr && g_resource_lines < kMaxResourceLines) {
        ++g_resource_lines;
        char utf8[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
        diag::log("nom : ressource %p = \"%s\"", static_cast<void*>(object), utf8);
    }
    return original_of<SetNameFn>(object, slot::kObjectSetName)(object, name);
}

// Ne journalise que les textures où la carte graphique écrit (cibles de rendu, profondeur, UAV).
void record_resource(const char* kind, const D3D12_RESOURCE_DESC* desc, void** resource) {
    if (desc == nullptr || resource == nullptr || *resource == nullptr) {
        return;
    }
    constexpr auto kWritable = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL |
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (desc->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        capture::on_buffer(static_cast<ID3D12Resource*>(*resource), *desc);
        return;
    }
    if (desc->Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || (desc->Flags & kWritable) == 0) {
        return;
    }
    // `*resource` est une interface dérivée de ID3D12Object.
    patch_vtable(*resource, slot::kObjectSetName, reinterpret_cast<void*>(&set_name_hook));
    capture::on_texture(static_cast<ID3D12Resource*>(*resource), *desc);
    if (g_resource_lines < kMaxResourceLines) {
        ++g_resource_lines;
        diag::log("texture %s %p : %llux%u format %d mips %u msaa %u flags 0x%X", kind, *resource, desc->Width,
                  desc->Height, static_cast<int>(desc->Format), desc->MipLevels, desc->SampleDesc.Count,
                  static_cast<unsigned>(desc->Flags));
    }
}

// Essai (nier_fsr_notzero.flag) : la mémoire neuve n'est pas remplie de zéros. Si Direct3D refuse le drapeau, on
// refait l'appel sans lui et on n'essaie plus.
std::atomic<bool> g_not_zeroed_refused{false};

bool want_not_zeroed() {
    return capture::resource_clock::not_zeroed.load(std::memory_order_relaxed) &&
           !g_not_zeroed_refused.load(std::memory_order_relaxed);
}

void refuse_not_zeroed(HRESULT result) {
    if (!g_not_zeroed_refused.exchange(true)) {
        diag::log("mémoire sans remplissage de zéros refusée (0x%08X) : appels d'origine", static_cast<unsigned>(result));
    }
}

uint64_t elapsed_since(const LARGE_INTEGER& before) {
    LARGE_INTEGER after;
    QueryPerformanceCounter(&after);
    return static_cast<uint64_t>(after.QuadPart - before.QuadPart);
}

HRESULT STDMETHODCALLTYPE create_committed_hook(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap,
                                                D3D12_HEAP_FLAGS heap_flags, const D3D12_RESOURCE_DESC* desc,
                                                D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                                REFIID riid, void** resource) {
    const auto original = original_of<CreateCommittedFn>(device, slot::kDeviceCreateCommittedResource);
    // Réserve de mémoire (nier_fsr_pool.flag) : la ressource est placée dans un bloc déjà réservé, comptée par le
    // hook de CreatePlacedResource.
    HRESULT pooled = E_FAIL;
    if (hooks::memory_pool::try_place(device, heap, heap_flags, desc, state, clear, riid, resource, pooled)) {
        return pooled;
    }
    LARGE_INTEGER before;
    QueryPerformanceCounter(&before);
    HRESULT result = E_FAIL;
    if (want_not_zeroed()) {
        result = original(device, heap, heap_flags | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED, desc, state, clear, riid,
                          resource);
        if (result == E_INVALIDARG) {
            refuse_not_zeroed(result);
            result = original(device, heap, heap_flags, desc, state, clear, riid, resource);
        }
    } else {
        result = original(device, heap, heap_flags, desc, state, clear, riid, resource);
    }
    capture::resource_clock::add(capture::resource_clock::committed, elapsed_since(before));
    if (SUCCEEDED(result)) {
        record_resource("committed", desc, resource);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE create_placed_hook(ID3D12Device* device, ID3D12Heap* heap, UINT64 offset,
                                             const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
                                             const D3D12_CLEAR_VALUE* clear, REFIID riid, void** resource) {
    LARGE_INTEGER before;
    QueryPerformanceCounter(&before);
    const HRESULT result = original_of<CreatePlacedFn>(device, slot::kDeviceCreatePlacedResource)(
        device, heap, offset, desc, state, clear, riid, resource);
    capture::resource_clock::add(capture::resource_clock::placed, elapsed_since(before));
    if (SUCCEEDED(result)) {
        record_resource("placed", desc, resource);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE create_heap_hook(ID3D12Device* device, const D3D12_HEAP_DESC* desc, REFIID riid,
                                           void** heap) {
    const auto original = original_of<CreateHeapFn>(device, slot::kDeviceCreateHeap);
    LARGE_INTEGER before;
    QueryPerformanceCounter(&before);
    HRESULT result = E_FAIL;
    if (desc && want_not_zeroed()) {
        D3D12_HEAP_DESC changed = *desc;
        changed.Flags |= D3D12_HEAP_FLAG_CREATE_NOT_ZEROED;
        result = original(device, &changed, riid, heap);
        if (result == E_INVALIDARG) {
            refuse_not_zeroed(result);
            result = original(device, desc, riid, heap);
        }
    } else {
        result = original(device, desc, riid, heap);
    }
    capture::resource_clock::add(capture::resource_clock::heaps, elapsed_since(before), desc ? desc->SizeInBytes : 0);
    return result;
}

// Toutes les 1500 images : ce que le jeu a créé comme mémoire graphique, et le temps passé.
void report_resources() {
    static unsigned frames = 0;
    static diag::Flag flag{L"nier_fsr_notzero.flag"};
    capture::resource_clock::not_zeroed.store(flag.read(), std::memory_order_relaxed);
    hooks::memory_pool::update_flag();
    hooks::spin_fix::update();
    hooks::load_clear::update(menu::smooth_loading_enabled());
    hooks::pad_poll::update(menu::empty_pads_enabled());
    hooks::time_step::update(menu::jump_control_enabled(), menu::even_steps_enabled(), menu::press_memory_enabled());
    hooks::state_filter::update(menu::skip_repeats_enabled());
    if (++frames < 1500) {
        return;
    }
    frames = 0;
    static uint64_t last[3][3] = {};
    capture::resource_clock::Kind* kinds[3] = {&capture::resource_clock::committed, &capture::resource_clock::placed,
                                               &capture::resource_clock::heaps};
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    double values[3][3];
    for (int i = 0; i < 3; ++i) {
        const uint64_t now[3] = {kinds[i]->created.load(), kinds[i]->ticks.load(), kinds[i]->bytes.load()};
        values[i][0] = static_cast<double>(now[0] - last[i][0]);
        values[i][1] = static_cast<double>(now[1] - last[i][1]) * 1000.0 / static_cast<double>(frequency.QuadPart);
        values[i][2] = static_cast<double>(now[2] - last[i][2]) / (1024.0 * 1024.0);
        for (int j = 0; j < 3; ++j) last[i][j] = now[j];
    }
    diag::log("mémoire graphique sur 1500 images : %.0f ressources propres (%.1f ms), %.0f placées (%.1f ms), "
              "%.0f tas (%.1f ms, %.0f Mo)%s",
              values[0][0], values[0][1], values[1][0], values[1][1], values[2][0], values[2][1], values[2][2],
              capture::resource_clock::not_zeroed.load() ? ", sans remplissage de zéros" : "");
    if (hooks::memory_pool::enabled()) {
        const auto pool = hooks::memory_pool::stats();
        diag::log("réserve de mémoire : %llu ressources placées en tout, %llu blocs, %.0f Mo réservés, %.0f Mo occupés, "
                  "laissées au jeu %llu (genre) et %llu (taille)",
                  pool.placed, pool.heaps, pool.reserved_mb, pool.used_mb, pool.skipped_kind, pool.skipped_large);
    }
}

HRESULT WINAPI create_device_hook(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device) {
    const HRESULT result = g_create_device(adapter, level, riid, device);
    // `device` nul : simple test de compatibilité.
    if (SUCCEEDED(result) && device != nullptr && *device != nullptr) {
        diag::log("D3D12CreateDevice : device %p (niveau 0x%X)", *device, static_cast<unsigned>(level));
        capture::on_device(static_cast<ID3D12Device*>(*device));
        patch_vtable(*device, slot::kDeviceCreateCommittedResource, reinterpret_cast<void*>(&create_committed_hook));
        patch_vtable(*device, slot::kDeviceCreatePlacedResource, reinterpret_cast<void*>(&create_placed_hook));
        patch_vtable(*device, slot::kDeviceCreateHeap, reinterpret_cast<void*>(&create_heap_hook));
        mip_bias::install(static_cast<ID3D12Device*>(*device));
    }
    return result;
}

// Saccades : durée entre deux présentations du jeu. Une seule file de présentation, donc un seul thread.
void measure_hitch() {
    static LARGE_INTEGER frequency{}, before{};
    static double average = 0, worst = 0;
    static unsigned hitches = 0;
    static ULONGLONG reported = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!frequency.QuadPart) {
        QueryPerformanceFrequency(&frequency);
        before = now;
        reported = GetTickCount64();
        return;
    }
    const double ms = 1000.0 * static_cast<double>(now.QuadPart - before.QuadPart) /
                      static_cast<double>(frequency.QuadPart);
    before = now;
    diag::bench::frame(ms);
    // Un à-coup : une image deux fois plus longue que d'habitude et d'au moins 12 ms.
    if (average > 0 && ms > 2 * average && ms > 12) {
        ++hitches;
    }
    worst = ms > worst ? ms : worst;
    average = average > 0 ? average * 0.98 + (ms < 100 ? ms : 100) * 0.02 : ms;
    const ULONGLONG tick = GetTickCount64();
    if (tick - reported >= 10000) {
        diag::log("saccades : %u à-coups sur 10 s, image la plus longue %.1f ms, habituelle %.1f ms", hitches, worst,
                  average);
        reported = tick;
        hitches = 0;
        worst = 0;
    }
}

void count_frame(IDXGISwapChain* chain) {
    measure_hitch();
    report_resources();
    const unsigned long long frame = ++g_frames;
    const ULONGLONG now = GetTickCount64();
    if (frame == 1) {
        g_last_report = now;
        g_frames_at_report = frame;
        diag::log("Present : première image sur la swap chain %p", static_cast<void*>(chain));
        return;
    }
    ULONGLONG last = g_last_report;
    if (now - last >= 10000 && g_last_report.compare_exchange_strong(last, now)) {
        const unsigned long long before = g_frames_at_report.exchange(frame);
        diag::log("Present : %llu images, %.1f FPS sur les 10 dernières secondes", frame,
                  static_cast<double>(frame - before) * 1000.0 / static_cast<double>(now - last));
    }
}

// NAMS masque la fenêtre quand l'échelle de rendu change en cours de partie (constaté aussi sans ce plugin) :
// une fenêtre masquée alors que le jeu continue d'afficher des images est remise à l'écran.
void keep_window_visible(IDXGISwapChain* chain) {
    static unsigned presents = 0;
    static unsigned restored = 0;
    static bool seen = false;
    static unsigned hidden = 0;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (++presents % 30 != 0 || restored >= 20 || FAILED(chain->GetDesc(&desc)) || !desc.OutputWindow) {
        return;
    }
    if (IsWindowVisible(desc.OutputWindow)) {
        seen = true;
        hidden = 0;
        return;
    }
    // Deux constats de suite, pour ne pas contrarier un masquage passager.
    if (seen && ++hidden >= 2) {
        hidden = 0;
        ++restored;
        ShowWindowAsync(desc.OutputWindow, SW_SHOW);
        diag::log("fenêtre du jeu masquée : réaffichée");
    }
}

HRESULT STDMETHODCALLTYPE present_hook(IDXGISwapChain* chain, UINT interval, UINT flags) {
    std::unique_lock<std::recursive_mutex> generating;
    if ((flags & DXGI_PRESENT_TEST) == 0) {
#if NIER_FSR_BENCH
        bench::game_jump::on_present();  // before any lock of ours
        bench::metrics::on_present();
#endif
        count_frame(chain);
        capture::on_present(chain);
        keep_window_visible(chain);
        generating = framegen::present();
#if NIER_FSR_BENCH
        bench::overlay::on_present(chain);
#endif
    }
    const diag::watch::Scope scope("Present d'origine");
    const HRESULT result = original_of<PresentFn>(chain, slot::kSwapChainPresent)(chain, interval, flags);
#if NIER_FSR_BENCH
    if ((flags & DXGI_PRESENT_TEST) == 0) {
        bench::metrics::after_present();
        bench::stall_sampler::after_present();
    }
#endif
    return result;
}

HRESULT STDMETHODCALLTYPE present1_hook(IDXGISwapChain1* chain, UINT interval, UINT flags,
                                        const DXGI_PRESENT_PARAMETERS* parameters) {
    std::unique_lock<std::recursive_mutex> generating;
    if ((flags & DXGI_PRESENT_TEST) == 0) {
#if NIER_FSR_BENCH
        bench::game_jump::on_present();  // before any lock of ours
        bench::metrics::on_present();
#endif
        count_frame(chain);
        capture::on_present(chain);
        keep_window_visible(chain);
        generating = framegen::present();
#if NIER_FSR_BENCH
        bench::overlay::on_present(chain);
#endif
    }
    const diag::watch::Scope scope("Present1 d'origine");
    const HRESULT result = original_of<Present1Fn>(chain, slot::kSwapChainPresent1)(chain, interval, flags, parameters);
#if NIER_FSR_BENCH
    if ((flags & DXGI_PRESENT_TEST) == 0) {
        bench::metrics::after_present();
        bench::stall_sampler::after_present();
    }
#endif
    return result;
}

// En D3D12, le "device" passé à la création d'une swap chain est la command queue.
void record_swap_chain(IUnknown* queue, IDXGISwapChain* chain) {
    DXGI_SWAP_CHAIN_DESC desc{};
    chain->GetDesc(&desc);
    ID3D12CommandQueue* d3d12_queue = nullptr;
    const bool is_d3d12 = SUCCEEDED(queue->QueryInterface(__uuidof(ID3D12CommandQueue),
                                                          reinterpret_cast<void**>(&d3d12_queue)));
    diag::log("swap chain %p : %ux%u format %d, %u tampons, queue D3D12 %p", static_cast<void*>(chain),
              desc.BufferDesc.Width, desc.BufferDesc.Height, static_cast<int>(desc.BufferDesc.Format),
              desc.BufferCount, static_cast<void*>(d3d12_queue));
    if (is_d3d12) {
        capture::on_queue(d3d12_queue);
        capture::on_swap_chain(chain);
#if NIER_FSR_BENCH
        bench::metrics::on_swap_chain(d3d12_queue, chain);
        bench::overlay::on_swap_chain(d3d12_queue, chain);
#endif
        d3d12_queue->Release();
        patch_vtable(chain, slot::kSwapChainPresent, reinterpret_cast<void*>(&present_hook));
        IDXGISwapChain1* chain1 = nullptr;
        if (SUCCEEDED(chain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&chain1)))) {
            patch_vtable(chain1, slot::kSwapChainPresent1, reinterpret_cast<void*>(&present1_hook));
            chain1->Release();
        }
    }
}

HRESULT STDMETHODCALLTYPE create_swap_chain_hook(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
                                                 IDXGISwapChain** chain) {
    const HRESULT result =
        original_of<CreateSwapChainFn>(factory, slot::kFactoryCreateSwapChain)(factory, device, desc, chain);
    if (SUCCEEDED(result) && chain != nullptr && *chain != nullptr) {
        record_swap_chain(device, *chain);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE create_swap_chain_for_hwnd_hook(IDXGIFactory2* factory, IUnknown* device, HWND window,
                                                          const DXGI_SWAP_CHAIN_DESC1* desc,
                                                          const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                                          IDXGIOutput* output, IDXGISwapChain1** chain) {
    const auto create = original_of<CreateSwapChainForHwndFn>(factory, slot::kFactoryCreateSwapChainForHwnd);
    // La swap chain interne de la génération d'images passe aussi par ici : on la laisse telle quelle.
    if (framegen::creating()) {
        const HRESULT made = create(factory, device, window, desc, fullscreen, output, chain);
#if NIER_FSR_BENCH
        if (SUCCEEDED(made) && chain && *chain) bench::screen_pacing::on_real_chain(*chain);
#endif
        return made;
    }
    ID3D12CommandQueue* queue = nullptr;
    if (device) {
        device->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue));
    }
    // Le jeu dessine plus petit que l'écran (échelle de rendu de NAMS) : plus d'agrandissement par FSR dans ce cas
    // (P2), et un mode FSR ne se cumule pas avec cette réduction.
    bool smaller = false;
    if (desc && window && desc->Width && desc->Height) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const float x = static_cast<float>(monitor.rcMonitor.right - monitor.rcMonitor.left) / static_cast<float>(desc->Width);
            const float y = static_cast<float>(monitor.rcMonitor.bottom - monitor.rcMonitor.top) / static_cast<float>(desc->Height);
            smaller = x > 1.05f && y > 1.05f && std::fabs(x - y) < 0.02f * x;
        }
        RECT client{};
        GetClientRect(window, &client);
        diag::log("création de swap chain : demandé %ux%u, fenêtre %ldx%ld, échelle de rendu de NAMS %s", desc->Width,
                  desc->Height, client.right, client.bottom, smaller ? "inférieure à 1" : "à 1");
    }
    if (smaller) {
        region::block();  // aussi pour un mode choisi plus tard dans le menu
    }
    if (smaller && region::enabled()) {
        diag::log("FSR mode ignoré : l'échelle de rendu de NAMS n'est pas 1 (mettre 1 pour utiliser un mode)");
        region::configure(1.0f);
        mip_bias::set(0.0f);
    }
    // P4 : la vitesse des objets n'existe qu'avec l'option Blur du jeu ; elle est forcée en mémoire si la vitesse des
    // objets est demandée (le flou de mouvement est retiré par le plugin). Les réglages du jeu sont chargés à ce stade.
    blur_force::start(menu::object_velocity_needed());
    // Génération d'images : la swap chain de FidelityFX, toujours derrière l'enveloppe. Créée même génération
    // coupée, pour pouvoir l'activer depuis le menu sans redémarrer (coupée, elle ne fait que recopier l'image).
    // nier_fsr_nativechain.flag garde la swap chain du jeu : la génération demande alors un redémarrage.
    const bool native_chain = GetFileAttributesW((diag::directory() + L"nier_fsr_nativechain.flag").c_str()) !=
                              INVALID_FILE_ATTRIBUTES;
    bool generating = false;
    if (queue && desc && chain && !output && (!fullscreen || fullscreen->Windowed) &&
        desc->Format == DXGI_FORMAT_R8G8B8A8_UNORM && (!native_chain || menu::frame_generation_enabled())) {
        framegen::set_library(diag::directory() + L"nier_fsr_ffx\\amd_fidelityfx_dx12.dll");
        generating = framegen::create_swap_chain(factory, queue, window, *desc, fullscreen, chain);
    }
    const HRESULT result = generating ? S_OK : create(factory, device, window, desc, fullscreen, output, chain);
    if (generating && SUCCEEDED(result) && chain != nullptr && *chain != nullptr) {
        proxy::set_borderless(true);
        proxy::set_release_callbacks(&framegen::stop, &framegen::release_swap_chain);
        proxy::wrap(chain, queue);
    }
    if (queue) {
        queue->Release();
    }
    if (SUCCEEDED(result) && chain != nullptr && *chain != nullptr) {
        record_swap_chain(device, *chain);
    }
    return result;
}

HRESULT WINAPI create_factory_hook(REFIID riid, void** factory) {
    const HRESULT result = g_create_factory(riid, factory);
    if (SUCCEEDED(result) && factory != nullptr && *factory != nullptr) {
        auto* unknown = static_cast<IUnknown*>(*factory);
        patch_vtable(unknown, slot::kFactoryCreateSwapChain, reinterpret_cast<void*>(&create_swap_chain_hook));
        IDXGIFactory2* factory2 = nullptr;
        if (SUCCEEDED(unknown->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2)))) {
            patch_vtable(factory2, slot::kFactoryCreateSwapChainForHwnd,
                         reinterpret_cast<void*>(&create_swap_chain_for_hwnd_hook));
            factory2->Release();
        }
    }
    return result;
}

}  // namespace

void install_d3d12_hooks() {
    static std::atomic<bool> installed{false};
    if (installed.exchange(true)) {
        return;
    }
    const bool device = patch_import("d3d12.dll", "D3D12CreateDevice", reinterpret_cast<void*>(&create_device_hook),
                                     reinterpret_cast<void**>(&g_create_device));
    proxy::set_resized_callback(&capture::on_swap_chain);
#if NIER_FSR_BENCH
    bench::metrics::set_frame_observer([](double ms) {
        bench::game_state::on_present(ms);
        bench::controller::on_frame(ms);
    });
    bench::metrics::set_run_handler(&bench::controller::on_command);
    menu::set_benchmark_action(&bench::overlay::open_from_menu);
#endif
    const bool factory = patch_import("dxgi.dll", "CreateDXGIFactory1", reinterpret_cast<void*>(&create_factory_hook),
                                      reinterpret_cast<void**>(&g_create_factory));
    diag::log("hooks : D3D12CreateDevice %s, CreateDXGIFactory1 %s", device ? "ok" : "ABSENT",
              factory ? "ok" : "ABSENT");
}

}  // namespace hooks
