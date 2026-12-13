#include "fsr/framegen.h"
#include "fsr/hudless.h"

#include <windows.h>

#include <dx12/ffx_api_dx12.h>
#include <ffx_api_loader.h>
#include <ffx_framegeneration.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <mutex>
#include <vector>

#include "diag/log.h"

namespace framegen {
namespace {

// FidelityFX appelle cette fonction pendant qu'il attend son thread d'affichage. Quand la fenêtre perd ou
// retrouve le premier plan, DXGI la modifie depuis ce thread et attend une réponse du thread de la fenêtre :
// sans lui répondre ici, les deux s'attendent et le jeu se fige.
std::atomic<HWND> g_window{nullptr};
std::atomic<unsigned> g_waits{0};

int32_t answer_window(wchar_t*, uint64_t) {
    ++g_waits;
    const HWND window = g_window;
    if (window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
        MSG message;  // traite les messages envoyés par d'autres threads, sans toucher à la file du jeu
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
    SwitchToThread();
    return 0;
}

// Récursif : pendant la présentation, la fenêtre peut traiter un message qui revient jusqu'ici.
std::recursive_mutex g_mutex;
std::wstring g_library;
ffxFunctions g_ffx{};
ffxContext g_swap_context = nullptr;
ffxContext g_context = nullptr;  // génération, à la taille d'affichage
IDXGISwapChain4* g_chain = nullptr;  // détenue par son appelant
ID3D12Device* g_device = nullptr;
UINT g_width = 0;
UINT g_height = 0;
uint64_t g_frame = 0;
bool g_configured = false;  // réglage de l'image en cours déjà envoyé
bool g_wanted = false;      // génération demandée pour cette image
bool g_failed = false;
std::atomic<bool> g_enabled{false};
std::atomic<unsigned> g_generated{0};
std::atomic<unsigned long long> g_generated_total{0};
thread_local bool t_creating = false;
// P5 : image sans interface, active par défaut (vérifiée en P5 : copiée et transmise à chaque image, vérificateur d'AMD
// sans avertissement). Sans elle, FidelityFX interpole aussi l'interface, qui tremble ou se dédouble.
// nier_fsr_p5_off.flag la coupe, pour comparer. La texture est créée avec le contexte, au repos en
// NON_PIXEL_SHADER_RESOURCE (l'état que FidelityFX attend), et n'est transmise qu'une fois qu'une copie a réussi.
diag::Flag g_p5_off{L"nier_fsr_p5_off.flag"};
// P5 point 3 : génération en asynchrone (file de calcul asynchrone), à mesurer avant de s'en servir. Commutable en
// direct : le contexte est refait, pour alterner les deux dans un même lancement (notes/bench/next_trials.md).
diag::Flag g_p5_async{L"nier_fsr_p5_async.flag"};
bool g_async = false;  // décidé à la création du contexte
std::atomic<bool> g_hudless_ready{false};
std::atomic<unsigned> g_hudless_passed{0};

std::unique_lock<std::recursive_mutex> take_lock(const char* who) {
    const diag::watch::Scope scope(who, g_frame);
    return std::unique_lock<std::recursive_mutex>(g_mutex);
}

bool load() {
    if (g_ffx.CreateContext) {
        return true;
    }
    const HMODULE module = LoadLibraryExW(g_library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) {
        diag::log("génération d'images : amd_fidelityfx_dx12.dll introuvable (0x%08lX)", GetLastError());
        return false;
    }
    ffxLoadFunctions(&g_ffx, module);
    return g_ffx.CreateContext && g_ffx.DestroyContext && g_ffx.Configure && g_ffx.Dispatch;
}

ffxReturnCode_t generate(ffxDispatchDescFrameGeneration* desc, void* context) {
    return g_ffx.Dispatch(static_cast<ffxContext*>(context), &desc->header);
}

// Diagnostics, sous le verrou. fgonly n'affiche que les images générées ; les trois autres sont les vues de
// débogage d'AMD (la vue complète n'affiche elle aussi que les images générées).
diag::Flag g_only{L"nier_fsr_fgonly.flag"};
diag::Flag g_debug_view{L"nier_fsr_fg_debug.flag"};
diag::Flag g_tear_lines{L"nier_fsr_fg_tearlines.flag"};
diag::Flag g_reset_indicators{L"nier_fsr_fg_resets.flag"};
// Rythme d'affichage (notes/bench/b4.md, b4_s44 et b4_s45) : les fils d'AMD dorment au lieu d'attendre en boucle
// (allowHybridSpin, allowWaitForSingleObjectOnFence) ; environ un cœur libéré, même régularité à l'écran.
// nier_fsr_fgspin.flag rend les réglages d'AMD par défaut, pour comparer.
diag::Flag g_spin{L"nier_fsr_fgspin.flag"};
int g_pacing = -1;  // réglage envoyé : -1 aucun, 0 défaut d'AMD, 1 sommeil

void apply_pacing() {
    const int wanted = g_spin.read() ? 0 : 1;
    if (!g_swap_context || wanted == g_pacing) return;
    FfxApiSwapchainFramePacingTuning tuning{};
    tuning.safetyMarginInMs = 0.1f;  // valeurs par défaut d'AMD
    tuning.varianceFactor = 0.1f;
    tuning.allowHybridSpin = wanted == 1;
    tuning.hybridSpinTime = 2;
    tuning.allowWaitForSingleObjectOnFence = wanted == 1;
    ffxConfigureDescFrameGenerationSwapChainKeyValueDX12 desc{};
    desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_KEYVALUE_DX12;
    desc.key = FFX_API_CONFIGURE_FG_SWAPCHAIN_KEY_FRAMEPACINGTUNING;
    desc.ptr = &tuning;
    const ffxReturnCode_t code = g_ffx.Configure(&g_swap_context, &desc.header);
    g_pacing = wanted;
    if (code == FFX_API_RETURN_OK) {
        diag::log("génération d'images : rythme %s", wanted ? "avec sommeil" : "par défaut d'AMD (attente active)");
    } else {
        diag::log("génération d'images : réglage du rythme refusé (0x%08X)", code);
    }
}

void configure(bool enabled) {
    ffxConfigureDescFrameGeneration desc{};
    desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    desc.swapChain = g_chain;
    desc.frameGenerationCallback = &generate;
    desc.frameGenerationCallbackUserContext = &g_context;
    desc.frameGenerationEnabled = enabled;
    desc.generationRect = {0, 0, static_cast<int32_t>(g_width), static_cast<int32_t>(g_height)};
    desc.onlyPresentGenerated = g_only.read();
    desc.allowAsyncWorkloads = g_async;
    desc.flags = (g_debug_view.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW : 0) |
                 (g_tear_lines.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES : 0) |
                 (g_reset_indicators.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_RESET_INDICATORS : 0);
    desc.frameID = g_frame;
    if (g_hudless_ready) {
        if (ID3D12Resource* hudless = hudless::output(g_frame)) {
            desc.HUDLessColor = ffxApiGetResourceDX12(hudless, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            ++g_hudless_passed;
        }
    }
    // détail : image x 8 + activée x 4 + compteur de changements d'état (2 bits)
    static unsigned s_changes = 0;
    static bool s_last = false;
    if (enabled != s_last) {
        ++s_changes;
        s_last = enabled;
        diag::log("génération d'images : réglage %s à l'image %llu", enabled ? "activé" : "coupé", static_cast<unsigned long long>(g_frame));
    }
    const diag::watch::Scope scope("ffxConfigure (génération)", g_frame * 8 + (enabled ? 4 : 0) + (s_changes & 3));
    const ffxReturnCode_t code = g_ffx.Configure(&g_context, &desc.header);
    if (code != FFX_API_RETURN_OK && !g_failed) {
        g_failed = true;
        diag::log("génération d'images : réglage refusé (0x%08X)", code);
    }
}

void wait_for_presents() {
    if (g_swap_context) {
        const diag::watch::Scope scope("attente des présentations (WaitForPresents)", g_frame);
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait{};
        wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
        g_ffx.Dispatch(&g_swap_context, &wait.header);
    }
}

void destroy_context() {
    if (g_context) {
        // Ordre d'AMD (combined.md, Shutdown) : couper la génération et retirer l'image sans interface avant de détruire.
        g_hudless_ready = false;
        configure(false);
        wait_for_presents();
        {
            const diag::watch::Scope scope("DestroyContext (génération)", g_frame);
            g_ffx.DestroyContext(&g_context, nullptr);
        }
        g_context = nullptr;
        hudless::destroy();
    }
}

// Vérificateur d'AMD, tant que nier_fsr_debugcheck.flag existe : il signale les entrées incorrectes.
int g_messages = 0;

void ffx_message(uint32_t type, const wchar_t* message) {
    if (g_messages < 20 && message) {
        ++g_messages;
        char utf8[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, message, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
        diag::log("génération d'images, %s : %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "erreur" : "avertissement", utf8);
    }
}

bool create_context(UINT render_width, UINT render_height, UINT width, UINT height) {
    if (g_context && width == g_width && height == g_height && g_async == g_p5_async.read()) {
        return true;
    }
    destroy_context();
    g_width = width;
    g_height = height;
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = g_device;
    ffxCreateContextDescFrameGeneration desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    desc.header.pNext = &backend.header;
    desc.displaySize = {width, height};
    desc.maxRenderSize = {width, height};
    desc.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    const bool hudless_wanted_here = !g_p5_off.read();
    g_async = g_p5_async.read();
    if (g_async) {
        desc.flags |= FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT;
    }
    const bool checked = GetFileAttributesW((diag::directory() + L"nier_fsr_debugcheck.flag").c_str()) !=
                         INVALID_FILE_ATTRIBUTES;
    if (checked) {
        desc.flags |= FFX_FRAMEGENERATION_ENABLE_DEBUG_CHECKING;
    }
    const diag::watch::Scope scope("CreateContext (génération)", g_frame);
    const ffxReturnCode_t code = g_ffx.CreateContext(&g_context, &desc.header, nullptr);
    if (code != FFX_API_RETURN_OK) {
        g_context = nullptr;
        g_failed = true;
        diag::log("génération d'images : contexte refusé (0x%08X)", code);
        return false;
    }
    diag::log("génération d'images : contexte %ux%u (scène %ux%u), travail %s", width, height, render_width,
              render_height, g_async ? "asynchrone" : "synchrone");
    if (g_ffx.Query) {
        FfxApiEffectMemoryUsage generation{};
        ffxQueryDescFrameGenerationGetGPUMemoryUsage memory{};
        memory.header.type = FFX_API_QUERY_DESC_TYPE_FRAMEGENERATION_GPU_MEMORY_USAGE;
        memory.gpuMemoryUsageFrameGeneration = &generation;
        const bool got = g_ffx.Query(&g_context, &memory.header) == FFX_API_RETURN_OK;
        FfxApiEffectMemoryUsage chain{};
        ffxQueryFrameGenerationSwapChainGetGPUMemoryUsageDX12 swap{};
        swap.header.type = FFX_API_QUERY_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_GPU_MEMORY_USAGE_DX12;
        swap.gpuMemoryUsageFrameGenerationSwapchain = &chain;
        const bool got_swap = g_swap_context && g_ffx.Query(&g_swap_context, &swap.header) == FFX_API_RETURN_OK;
        diag::log("génération d'images : mémoire vidéo %s Mo (contexte), %s Mo (swap chain)",
                  got ? std::to_string(generation.totalUsageInBytes / 1048576).c_str() : "?",
                  got_swap ? std::to_string(chain.totalUsageInBytes / 1048576).c_str() : "?");
    }
    if (hudless_wanted_here) {
        const bool made = hudless::create(g_device, width, height, g_async ? 2 : 1);
        diag::log("P5 : image sans interface %ux%u R8G8B8A8 (copie R11G11B10F, conversion à la présentation) : %s",
                  width, height, made ? "prête" : "indisponible");
    }
    if (checked) {
        ffxConfigureDescGlobalDebug1 debug{};
        debug.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG1;
        debug.fpMessage = &ffx_message;
        debug.debugLevel = 1;
        diag::log("génération d'images : vérificateur AMD activé (0x%08X)", g_ffx.Configure(&g_context, &debug.header));
    }
    return true;
}

}  // namespace

void set_library(const std::wstring& path) {
    const std::lock_guard lock(g_mutex);
    g_library = path;
}

bool create_swap_chain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND window,
                       const DXGI_SWAP_CHAIN_DESC1& desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                       IDXGISwapChain1** chain) {
    const std::lock_guard lock(g_mutex);
    if (g_swap_context || !factory || !queue || !chain || !load() ||
        FAILED(queue->GetDevice(IID_PPV_ARGS(&g_device)))) {
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 wanted = desc;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC full = fullscreen ? *fullscreen : DXGI_SWAP_CHAIN_FULLSCREEN_DESC{};
    IDXGISwapChain4* created = nullptr;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    create.swapchain = &created;
    create.hwnd = window;
    create.desc = &wanted;
    create.fullscreenDesc = fullscreen ? &full : nullptr;
    create.dxgiFactory = factory;
    create.gameQueue = queue;
    t_creating = true;
    const ffxReturnCode_t code = g_ffx.CreateContext(&g_swap_context, &create.header, nullptr);
    t_creating = false;
    if (code != FFX_API_RETURN_OK || !created) {
        g_swap_context = nullptr;
        diag::log("génération d'images : swap chain refusée (0x%08X)", code);
        return false;
    }
    g_chain = created;
    g_window = window;
    // Comme dans l'exemple d'AMD : DXGI ne réagit pas lui-même à Alt+Entrée ni aux changements de la fenêtre.
    IDXGIFactory* parent = nullptr;
    if (SUCCEEDED(created->GetParent(IID_PPV_ARGS(&parent)))) {
        parent->MakeWindowAssociation(window, DXGI_MWA_NO_WINDOW_CHANGES);
        parent->Release();
    }
    ffxConfigureDescFrameGenerationSwapChainKeyValueDX12 wait{};
    wait.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_KEYVALUE_DX12;
    wait.key = FFX_API_CONFIGURE_FG_SWAPCHAIN_KEY_WAITCALLBACK;
    wait.ptr = reinterpret_cast<void*>(&answer_window);
    const ffxReturnCode_t callback = g_ffx.Configure(&g_swap_context, &wait.header);
    if (callback != FFX_API_RETURN_OK) {
        diag::log("génération d'images : fonction d'attente refusée (0x%08X)", callback);
    }
    g_failed = false;
    g_frame = 0;
    g_pacing = -1;
    *chain = created;
    diag::log("génération d'images : swap chain FidelityFX créée");
    return true;
}

bool creating() { return t_creating; }

void set_enabled(bool enabled) { g_enabled = enabled; }

// Temps par passe : posé par capture (capture::mark_plugin_work), absent des tests.
void (*g_marker)(ID3D12GraphicsCommandList*, const char*) = nullptr;

void set_work_marker(void (*marker)(ID3D12GraphicsCommandList*, const char*)) { g_marker = marker; }

void prepare(const fsr::Prepared& in) {
    const auto lock = take_lock("verrou de génération : prepare");
    DXGI_SWAP_CHAIN_DESC1 chain{};
    if (!g_chain || g_failed || !g_enabled || FAILED(g_chain->GetDesc1(&chain)) || chain.Width < in.width ||
        chain.Height < in.height || !create_context(in.width, in.height, chain.Width, chain.Height)) {
        return;
    }
    // Ordre demandé par AMD : régler l'image (même numéro) avant de la préparer.
    // Un changement de plan ne s'interpole pas.
    g_wanted = !in.reset && in.camera.continuous;
    configure(g_wanted);
    g_configured = true;
    ffxDispatchDescFrameGenerationPrepare desc{};
    desc.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
    desc.frameID = g_frame;
    desc.commandList = in.list;
    desc.renderSize = {in.width, in.height};
    desc.jitterOffset = {in.jitter_x, in.jitter_y};
    desc.motionVectorScale = {1, 1};  // déjà en pixels
    desc.frameTimeDelta = in.frame_ms;
    desc.cameraNear = in.camera.near_plane;
    desc.cameraFar = in.camera.far_plane;
    desc.cameraFovAngleVertical = in.camera.fov_y;
    desc.viewSpaceToMetersFactor = 1;
    desc.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    ffxDispatchDescFrameGenerationPrepareCameraInfo view{};
    view.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_CAMERAINFO;
    for (int axis = 0; axis < 3; ++axis) {
        view.cameraPosition[axis] = in.camera.position[axis];
        view.cameraRight[axis] = in.camera.right[axis];
        view.cameraUp[axis] = in.camera.up[axis];
        view.cameraForward[axis] = in.camera.forward[axis];
    }
    desc.header.pNext = reinterpret_cast<ffxApiHeader*>(&view.header);
    if (g_marker) g_marker(in.list, "plugin : préparation de la génération d'images");
    const diag::watch::Scope scope("ffxDispatch préparation", g_frame);
    const ffxReturnCode_t code = g_ffx.Dispatch(&g_context, &desc.header);
    if (code != FFX_API_RETURN_OK) {
        g_failed = true;
        diag::log("génération d'images : préparation refusée (0x%08X)", code);
    }
}

std::unique_lock<std::recursive_mutex> present() {
    auto lock = take_lock("verrou de génération : present");
    if (!g_swap_context) {
        return {};
    }
    apply_pacing();
    if (g_context && g_wanted && !g_failed) {
        // P5 point 4 : régularité des images rendues pendant que la génération travaille.
        static LARGE_INTEGER s_last{};
        static std::vector<float> s_gaps;
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        if (s_last.QuadPart != 0) {
            s_gaps.push_back(static_cast<float>(1000.0 * static_cast<double>(now.QuadPart - s_last.QuadPart) /
                                                static_cast<double>(frequency.QuadPart)));
        }
        s_last = now;
        if (s_gaps.size() >= 1500) {
            std::vector<float> sorted = s_gaps;
            std::sort(sorted.begin(), sorted.end());
            double sum = 0;
            for (const float gap : s_gaps) {
                sum += gap;
            }
            const double mean = sum / static_cast<double>(s_gaps.size());
            unsigned slow = 0;
            for (const float gap : s_gaps) {
                slow += gap > 1.5 * mean ? 1 : 0;
            }
            diag::log("P5 : régularité sur %zu images rendues : moyenne %.2f ms, 99e centile %.2f, pire %.2f, "
                      "%u à plus de 1,5 fois la moyenne, travail %s",
                      s_gaps.size(), mean, sorted[sorted.size() * 99 / 100], sorted.back(), slow,
                      g_async ? "asynchrone" : "synchrone");
            s_gaps.clear();
        }
    }
    if (g_context) {
        // Image sans scène préparée (menus, chargements) : affichée telle quelle.
        if (!g_configured) {
            g_wanted = false;
            configure(false);
        }
        if (g_wanted && !g_failed) {
            ++g_generated;
            ++g_generated_total;
        }
    }
    g_configured = false;
    g_wanted = false;
    ++g_frame;  // doit avancer d'exactement 1 par image
    return lock;
}

unsigned take_generated() { return g_generated.exchange(0); }
unsigned long long generated_total() { return g_generated_total.load(); }

bool hudless_wanted() { return hudless::output(0) != nullptr && g_enabled; }

bool capture_hudless(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES state) {
    return g_enabled && hudless::record_copy(list, image, state);
}

// Avant la présentation du jeu : l'image sans interface de cette image devient utilisable.
void submit_hudless(ID3D12CommandQueue* queue) {
    const auto lock = take_lock("verrou de génération : image sans interface");
    if (hudless::convert(queue, g_frame)) {
        g_hudless_ready = true;
    }
}

unsigned take_hudless_passed() { return g_hudless_passed.exchange(0); }

unsigned take_waits() { return g_waits.exchange(0); }

void stop() {
    const std::lock_guard lock(g_mutex);
    destroy_context();
    wait_for_presents();
}

bool has_swap_chain() {
    return g_swap_context != nullptr;
}

void set_overlay(ID3D12Resource* ui) {
    if (!g_swap_context) {
        return;
    }
    ffxConfigureDescFrameGenerationSwapChainRegisterUiResourceDX12 desc{};
    desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_REGISTERUIRESOURCE_DX12;
    if (ui) {
        desc.uiResource = ffxApiGetResourceDX12(ui, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        desc.flags = FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_USE_PREMUL_ALPHA;
    }
    const ffxReturnCode_t code = g_ffx.Configure(&g_swap_context, &desc.header);
    if (code != FFX_API_RETURN_OK) {
        diag::log("génération d'images : surface d'interface refusée (0x%08X)", code);
    }
}

void release_swap_chain() {
    const std::lock_guard lock(g_mutex);
    if (g_swap_context) {
        g_ffx.DestroyContext(&g_swap_context, nullptr);
        g_swap_context = nullptr;
        g_chain = nullptr;
    }
    if (g_device) {
        g_device->Release();
        g_device = nullptr;
    }
}

}  // namespace framegen
