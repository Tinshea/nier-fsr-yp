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

std::mutex g_mutex;
std::wstring g_library;
ffxFunctions g_ffx{};
ffxContext g_swap_context = nullptr;
ffxContext g_context = nullptr;  // génération, à la taille d'affichage
IDXGISwapChain4* g_chain = nullptr;  // détenue par son appelant
ID3D12Device* g_device = nullptr;
UINT g_width = 0;
UINT g_height = 0;
uint64_t g_frame = 0;
bool g_prepared = false;
bool g_running = false;
bool g_failed = false;
std::atomic<bool> g_enabled{false};
std::atomic<unsigned> g_generated{0};
thread_local bool t_creating = false;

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

void configure(bool enabled) {
    ffxConfigureDescFrameGeneration desc{};
    desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    desc.swapChain = g_chain;
    desc.frameGenerationCallback = &generate;
    desc.frameGenerationCallbackUserContext = &g_context;
    desc.frameGenerationEnabled = enabled;
    desc.generationRect = {0, 0, static_cast<int32_t>(g_width), static_cast<int32_t>(g_height)};
    desc.frameID = g_frame;
    const ffxReturnCode_t code = g_ffx.Configure(&g_context, &desc.header);
    if (code != FFX_API_RETURN_OK && !g_failed) {
        g_failed = true;
        diag::log("génération d'images : réglage refusé (0x%08X)", code);
    }
}

void wait_for_presents() {
    if (g_swap_context) {
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait{};
        wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
        g_ffx.Dispatch(&g_swap_context, &wait.header);
    }
}

void destroy_context() {
    if (g_context) {
        configure(false);
        wait_for_presents();
        g_ffx.DestroyContext(&g_context, nullptr);
        g_context = nullptr;
        g_running = false;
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
    const ffxReturnCode_t code = g_ffx.CreateContext(&g_context, &desc.header, nullptr);
    if (code != FFX_API_RETURN_OK) {
        g_context = nullptr;
        g_failed = true;
        diag::log("génération d'images : contexte refusé (0x%08X)", code);
        return false;
    }
    diag::log("génération d'images : contexte %ux%u (scène %ux%u)", width, height, render_width, render_height);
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
    g_failed = false;
    g_frame = 0;
    *chain = created;
    diag::log("génération d'images : swap chain FidelityFX créée");
    return true;
}

bool creating() { return t_creating; }

void set_enabled(bool enabled) { g_enabled = enabled; }

void prepare(const fsr::Prepared& in) {
    const std::lock_guard lock(g_mutex);
    DXGI_SWAP_CHAIN_DESC1 chain{};
    if (!g_chain || g_failed || !g_enabled || FAILED(g_chain->GetDesc1(&chain)) || chain.Width < in.width ||
        chain.Height < in.height || !create_context(in.width, in.height, chain.Width, chain.Height)) {
        return;
    }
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
    const ffxReturnCode_t code = g_ffx.Dispatch(&g_context, &desc.header);
    if (code != FFX_API_RETURN_OK) {
        g_failed = true;
        diag::log("génération d'images : préparation refusée (0x%08X)", code);
        return;
    }
    // Un changement de plan ne s'interpole pas.
    g_prepared = !in.reset && in.camera.continuous;
}

void present() {
    const std::lock_guard lock(g_mutex);
    if (!g_context) {
        return;
    }
    // Image sans scène préparée (menus, chargements) : affichée telle quelle.
    DXGI_SWAP_CHAIN_DESC1 chain{};
    const bool enabled = g_enabled && g_prepared && !g_failed && SUCCEEDED(g_chain->GetDesc1(&chain)) &&
                         chain.Width == g_width && chain.Height == g_height;
    configure(enabled);
    if (enabled) {
        ++g_generated;
    }
    if (enabled != g_running) {
        g_running = enabled;
    }
    g_prepared = false;
    ++g_frame;
}

unsigned take_generated() { return g_generated.exchange(0); }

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
