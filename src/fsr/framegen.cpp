#include "fsr/framegen.h"

#include <windows.h>

#include <dx12/ffx_api_dx12.h>
#include <ffx_api_loader.h>
#include <ffx_framegeneration.h>

#include <atomic>
#include <mutex>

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
thread_local bool t_creating = false;
// P5 : image sans interface. La texture est créée avec le contexte, au repos en NON_PIXEL_SHADER_RESOURCE (l'état
// que FidelityFX attend), et n'est transmise qu'une fois qu'une copie a réussi.
diag::Flag g_p5{L"nier_fsr_p5.flag"};
std::atomic<ID3D12Resource*> g_hudless{nullptr};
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

void configure(bool enabled) {
    ffxConfigureDescFrameGeneration desc{};
    desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    desc.swapChain = g_chain;
    desc.frameGenerationCallback = &generate;
    desc.frameGenerationCallbackUserContext = &g_context;
    desc.frameGenerationEnabled = enabled;
    desc.generationRect = {0, 0, static_cast<int32_t>(g_width), static_cast<int32_t>(g_height)};
    desc.onlyPresentGenerated = g_only.read();
    desc.flags = (g_debug_view.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW : 0) |
                 (g_tear_lines.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES : 0) |
                 (g_reset_indicators.read() ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_RESET_INDICATORS : 0);
    desc.frameID = g_frame;
    if (g_hudless_ready) {
        if (ID3D12Resource* hudless = g_hudless.load()) {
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
        configure(false);
        wait_for_presents();
        {
            const diag::watch::Scope scope("DestroyContext (génération)", g_frame);
            g_ffx.DestroyContext(&g_context, nullptr);
        }
        g_context = nullptr;
        g_hudless_ready = false;
        if (ID3D12Resource* hudless = g_hudless.exchange(nullptr)) {
            hudless->Release();
        }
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
    if (g_context && width == g_width && height == g_height) {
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
    // P5 : l'image sans interface est en R11G11B10F, pas en R8G8B8A8 comme la swap chain.
    ffxCreateContextDescFrameGenerationHudless hudless{};
    hudless.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
    hudless.hudlessBackBufferFormat = FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
    const bool hudless_wanted_here = g_p5.read();
    if (hudless_wanted_here) {
        backend.header.pNext = &hudless.header;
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
    diag::log("génération d'images : contexte %ux%u (scène %ux%u)", width, height, render_width, render_height);
    if (hudless_wanted_here) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC texture{};
        texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texture.Width = width;
        texture.Height = height;
        texture.DepthOrArraySize = 1;
        texture.MipLevels = 1;
        texture.Format = DXGI_FORMAT_R11G11B10_FLOAT;
        texture.SampleDesc.Count = 1;
        ID3D12Resource* created = nullptr;
        const HRESULT made = g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture,
                                                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr,
                                                               IID_PPV_ARGS(&created));
        diag::log("P5 : texture de l'image sans interface %ux%u R11G11B10F (0x%08lX)", width, height, made);
        g_hudless = SUCCEEDED(made) ? created : nullptr;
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
    *chain = created;
    diag::log("génération d'images : swap chain FidelityFX créée");
    return true;
}

bool creating() { return t_creating; }

void set_enabled(bool enabled) { g_enabled = enabled; }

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
    if (g_context) {
        // Image sans scène préparée (menus, chargements) : affichée telle quelle.
        if (!g_configured) {
            g_wanted = false;
            configure(false);
        }
        if (g_wanted && !g_failed) {
            ++g_generated;
        }
    }
    g_configured = false;
    g_wanted = false;
    ++g_frame;  // doit avancer d'exactement 1 par image
    return lock;
}

unsigned take_generated() { return g_generated.exchange(0); }

bool hudless_wanted() { return g_hudless.load() != nullptr && g_enabled; }

bool capture_hudless(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES state) {
    ID3D12Resource* target = g_hudless.load();
    if (!target || !list || !image || !g_enabled) {
        return false;
    }
    const D3D12_RESOURCE_DESC wanted = target->GetDesc();
    const D3D12_RESOURCE_DESC given = image->GetDesc();
    if (given.Format != wanted.Format || given.Width != wanted.Width || given.Height != wanted.Height) {
        return false;
    }
    const auto transition = [](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        return barrier;
    };
    D3D12_RESOURCE_BARRIER before[2] = {transition(image, state, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                        transition(target, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                                   D3D12_RESOURCE_STATE_COPY_DEST)};
    list->ResourceBarrier(2, before);
    list->CopyResource(target, image);
    D3D12_RESOURCE_BARRIER after[2] = {transition(image, D3D12_RESOURCE_STATE_COPY_SOURCE, state),
                                       transition(target, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)};
    list->ResourceBarrier(2, after);
    g_hudless_ready = true;
    return true;
}

unsigned take_hudless_passed() { return g_hudless_passed.exchange(0); }

unsigned take_waits() { return g_waits.exchange(0); }

void stop() {
    const std::lock_guard lock(g_mutex);
    destroy_context();
    wait_for_presents();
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
