#include "present/proxy.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "diag/log.h"
#include "fsr/list_state.h"

namespace proxy {
namespace {

constexpr UINT kMaxBuffers = 8;
constexpr auto kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kPresent = D3D12_RESOURCE_STATE_PRESENT;

std::recursive_mutex g_mutex;
void (*g_before_release)() = nullptr;  // arrêt de la génération, avant de libérer la swap chain
void (*g_after_release)() = nullptr;   // contexte de la swap chain de FidelityFX, après
const void* g_owner = nullptr;   // l'enveloppe qui utilise l'état ci-dessous
ID3D12CommandQueue* g_queue = nullptr;
ID3D12Device* g_device = nullptr;
UINT g_render_width = 0;
UINT g_render_height = 0;
UINT g_count = 0;
UINT g_index = 0;  // tampon intermédiaire en cours ; indépendant de celui de la vraie swap chain
UINT g_flags = 0;
ID3D12Resource* g_proxies[kMaxBuffers]{};  // au repos en PRESENT, comme les vrais tampons
ID3D12CommandAllocator* g_allocators[kMaxBuffers]{};
UINT64 g_submitted[kMaxBuffers]{};
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
UINT64 g_value = 0;
void (*g_resized)(IDXGISwapChain*) = nullptr;

template <typename T>
void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

void wait_for(UINT64 value) {
    if (g_fence && g_fence->GetCompletedValue() < value) {
        g_fence->SetEventOnCompletion(value, nullptr);
    }
}

// Tout ce que la file a reçu, travail du jeu compris.
void wait_idle() {
    const diag::watch::Scope scope("proxy::wait_idle");
    if (g_queue && g_fence && SUCCEEDED(g_queue->Signal(g_fence, ++g_value))) {
        wait_for(g_value);
    }
}

void release_textures() {
    for (ID3D12Resource*& buffer : g_proxies) {
        release(buffer);
    }
}

ID3D12Resource* create_texture(UINT width, UINT height, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = kFormat;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ID3D12Resource* resource = nullptr;
    g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource));
    return resource;
}

// Les tampons que voit le jeu ; au départ la vraie swap chain a la même taille.
bool create_textures() {
    release_textures();
    for (UINT i = 0; i < g_count; ++i) {
        g_proxies[i] = create_texture(g_render_width, g_render_height, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kPresent);
        if (!g_proxies[i]) {
            release_textures();
            return false;
        }
    }
    g_index = 0;
    return true;
}

bool create_objects() {
    if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) {
        return false;
    }
    for (ID3D12CommandAllocator*& allocator : g_allocators) {
        if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) {
            return false;
        }
    }
    return SUCCEEDED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[0], nullptr,
                                                 IID_PPV_ARGS(&g_list))) &&
           SUCCEEDED(g_list->Close());
}

void release_all() {
    release_textures();
    release(g_list);
    for (ID3D12CommandAllocator*& allocator : g_allocators) {
        release(allocator);
    }
    release(g_fence);
    release(g_device);
    release(g_queue);
    g_owner = nullptr;
    g_value = 0;
    for (UINT64& value : g_submitted) {
        value = 0;
    }
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

// Copie l'image du jeu dans le vrai tampon (même taille).
void record(UINT index, ID3D12Resource* real) {
    ID3D12Resource* source = g_proxies[index];
    const D3D12_RESOURCE_BARRIER before[] = {
        transition(source, kPresent, D3D12_RESOURCE_STATE_COPY_SOURCE),
        transition(real, kPresent, D3D12_RESOURCE_STATE_COPY_DEST),
    };
    g_list->ResourceBarrier(2, before);
    g_list->CopyResource(real, source);
    const D3D12_RESOURCE_BARRIER after[] = {
        transition(source, D3D12_RESOURCE_STATE_COPY_SOURCE, kPresent),
        transition(real, D3D12_RESOURCE_STATE_COPY_DEST, kPresent),
    };
    g_list->ResourceBarrier(2, after);
}

// Porte le tampon intermédiaire courant dans le vrai tampon, avant l'affichage.
void copy_current(IDXGISwapChain4* real_chain) {
    const UINT index = g_index;
    const UINT target = real_chain->GetCurrentBackBufferIndex();
    ID3D12Resource* real = nullptr;
    if (!g_proxies[index] || FAILED(real_chain->GetBuffer(target, IID_PPV_ARGS(&real)))) {
        return;
    }
    {
        const list_state::Ours ours;
        wait_for(g_submitted[index]);
        if (SUCCEEDED(g_allocators[index]->Reset()) && SUCCEEDED(g_list->Reset(g_allocators[index], nullptr))) {
            record(index, real);
            if (SUCCEEDED(g_list->Close())) {
                ID3D12CommandList* lists[] = {g_list};
                g_queue->ExecuteCommandLists(1, lists);
                if (SUCCEEDED(g_queue->Signal(g_fence, ++g_value))) {
                    g_submitted[index] = g_value;
                }
            }
        }
    }
    real->Release();
}

bool g_borderless = false;

// La fenêtre couvre l'écran sans bordure, ou reprend son style et sa place.
struct Windowed {
    LONG_PTR style = 0;
    RECT rect{};
    bool full = false;
};
Windowed g_window_state;

void set_window_full(HWND window, bool full) {
    if (full == g_window_state.full) {
        return;
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!window || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        return;
    }
    if (full) {
        g_window_state.style = GetWindowLongPtrW(window, GWL_STYLE);
        GetWindowRect(window, &g_window_state.rect);
        SetWindowLongPtrW(window, GWL_STYLE, (g_window_state.style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    } else {
        SetWindowLongPtrW(window, GWL_STYLE, g_window_state.style);
    }
    g_window_state.full = full;
    const RECT& to = full ? monitor.rcMonitor : g_window_state.rect;
    SetWindowPos(window, HWND_TOP, to.left, to.top, to.right - to.left, to.bottom - to.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
}

// La swap chain que voit le jeu. La vraie reste intacte : les surcouches (Steam, pilote) qui s'y
// accrochent continuent de voir les vrais tampons, à la taille de la fenêtre.
class Wrapper final : public IDXGISwapChain4 {
public:
    explicit Wrapper(IDXGISwapChain4* real) : real_(real) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDXGIObject) || riid == __uuidof(IDXGIDeviceSubObject) ||
            riid == __uuidof(IDXGISwapChain) || riid == __uuidof(IDXGISwapChain1) ||
            riid == __uuidof(IDXGISwapChain2) || riid == __uuidof(IDXGISwapChain3) ||
            riid == __uuidof(IDXGISwapChain4)) {
            AddRef();
            *object = static_cast<IDXGISwapChain4*>(this);
            return S_OK;
        }
        return real_->QueryInterface(riid, object);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (left == 0) {
            bool owner = false;
            {
                const std::lock_guard lock(g_mutex);
                if (g_owner == this) {
                    owner = true;
                    wait_idle();
                    release_all();
                    g_owner = nullptr;
                }
            }
            // Ordre d'AMD (combined.md, Shutdown) : couper la génération et détruire son contexte, libérer la swap
            // chain, puis détruire le contexte de la swap chain de FidelityFX. Hors du verrou de l'enveloppe.
            if (owner) {
                diag::log("arrêt : la swap chain du jeu est libérée, génération d'images coupée");
                if (g_before_release) {
                    g_before_release();
                }
            }
            real_->Release();
            if (owner) {
                if (g_after_release) {
                    g_after_release();
                }
                diag::log("arrêt : contextes de FidelityFX détruits");
            }
            delete this;
        }
        return left;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT size, const void* data) override {
        return real_->SetPrivateData(name, size, data);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name, const IUnknown* data) override {
        return real_->SetPrivateDataInterface(name, data);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* size, void* data) override {
        return real_->GetPrivateData(name, size, data);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override { return real_->GetParent(riid, parent); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override { return real_->GetDevice(riid, device); }

    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        before_present(flags);
        return after_present(flags, real_->Present(interval, flags));
    }
    HRESULT STDMETHODCALLTYPE Present1(UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) override {
        before_present(flags);
        return after_present(flags, real_->Present1(interval, flags, parameters));
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID riid, void** buffer) override {
        const std::lock_guard lock(g_mutex);
        if (owns()) {
            if (index >= g_count || !g_proxies[index] || !buffer) {
                return DXGI_ERROR_INVALID_CALL;
            }
            return g_proxies[index]->QueryInterface(riid, buffer);
        }
        return real_->GetBuffer(index, riid, buffer);
    }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen, IDXGIOutput* output) override {
        diag::log("plein écran demandé par le jeu : %s%s", fullscreen ? "oui" : "non",
                  g_borderless ? " (remplacé par sans bordure)" : "");
        if (!g_borderless) {
            return real_->SetFullscreenState(fullscreen, output);
        }
        HWND window = nullptr;
        real_->GetHwnd(&window);
        set_window_full(window, fullscreen != FALSE);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen, IDXGIOutput** output) override {
        if (!g_borderless) {
            return real_->GetFullscreenState(fullscreen, output);
        }
        if (fullscreen) {
            *fullscreen = g_window_state.full;
        }
        if (output) {
            *output = nullptr;
            if (g_window_state.full) {
                real_->GetContainingOutput(output);
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override {
        const HRESULT result = real_->GetDesc(desc);
        if (SUCCEEDED(result) && g_borderless) {
            desc->Windowed = !g_window_state.full;
        }
        const std::lock_guard lock(g_mutex);
        if (SUCCEEDED(result) && owns()) {
            desc->BufferDesc.Width = g_render_width;
            desc->BufferDesc.Height = g_render_height;
        }
        return result;
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format,
                                            UINT flags) override {
        return resize([&] { return real_->ResizeBuffers(count, width, height, format, flags); });
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* target) override {
        return real_->ResizeTarget(target);
    }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override {
        return real_->GetContainingOutput(output);
    }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* statistics) override {
        return real_->GetFrameStatistics(statistics);
    }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* count) override { return real_->GetLastPresentCount(count); }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) override {
        const HRESULT result = real_->GetDesc1(desc);
        const std::lock_guard lock(g_mutex);
        if (SUCCEEDED(result) && owns()) {
            desc->Width = g_render_width;
            desc->Height = g_render_height;
        }
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) override {
        const HRESULT result = real_->GetFullscreenDesc(desc);
        if (SUCCEEDED(result) && g_borderless) {
            desc->Windowed = !g_window_state.full;
        }
        return result;
    }
    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* window) override { return real_->GetHwnd(window); }
    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID riid, void** window) override {
        return real_->GetCoreWindow(riid, window);
    }
    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override { return real_->IsTemporaryMonoSupported(); }
    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** output) override {
        return real_->GetRestrictToOutput(output);
    }
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* color) override {
        return real_->SetBackgroundColor(color);
    }
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* color) override { return real_->GetBackgroundColor(color); }
    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION rotation) override { return real_->SetRotation(rotation); }
    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* rotation) override {
        return real_->GetRotation(rotation);
    }
    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT width, UINT height) override {
        return real_->SetSourceSize(width, height);
    }
    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* width, UINT* height) override {
        return real_->GetSourceSize(width, height);
    }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override {
        return real_->SetMaximumFrameLatency(latency);
    }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* latency) override {
        return real_->GetMaximumFrameLatency(latency);
    }
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override {
        return real_->GetFrameLatencyWaitableObject();
    }
    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F* matrix) override {
        return real_->SetMatrixTransform(matrix);
    }
    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F* matrix) override {
        return real_->GetMatrixTransform(matrix);
    }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override {
        const std::lock_guard lock(g_mutex);
        return owns() ? g_index : real_->GetCurrentBackBufferIndex();
    }
    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* support) override {
        return real_->CheckColorSpaceSupport(space, support);
    }
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) override {
        return real_->SetColorSpace1(space);
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
                                             const UINT* masks, IUnknown* const* queues) override {
        return resize([&] { return real_->ResizeBuffers1(count, width, height, format, flags, masks, queues); });
    }
    HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE type, UINT size, void* data) override {
        return real_->SetHDRMetaData(type, size, data);
    }

private:
    ~Wrapper() = default;

    bool owns() const { return g_owner == this; }

    void before_present(UINT flags) {
        const diag::watch::Scope scope("proxy::before_present");
        const std::lock_guard lock(g_mutex);
        if (owns() && (flags & DXGI_PRESENT_TEST) == 0) {
            copy_current(real_);
        }
    }

    HRESULT after_present(UINT flags, HRESULT result) {
        const diag::watch::Scope scope("proxy::after_present");
        const std::lock_guard lock(g_mutex);
        if (owns() && (flags & DXGI_PRESENT_TEST) == 0 && SUCCEEDED(result)) {
            g_index = (g_index + 1) % g_count;
        }
        return result;
    }

    // Le jeu change la taille ou le nombre de tampons. `call` transmet à la vraie swap chain.
    template <typename Call>
    HRESULT resize(Call call) {
        HRESULT result;
        {
            const std::lock_guard lock(g_mutex);
            if (!owns()) {
                return call();
            }
            wait_idle();
            release_textures();  // le jeu a rendu ses références
            result = call();
            DXGI_SWAP_CHAIN_DESC1 now{};
            if (SUCCEEDED(real_->GetDesc1(&now))) {
                g_render_width = now.Width;
                g_render_height = now.Height;
                g_count = now.BufferCount;
                g_flags = now.Flags;
            }
            if (now.Format != kFormat || g_count > kMaxBuffers || !create_textures()) {
                diag::log("enveloppe abandonnée après redimensionnement");
                release_all();  // l'enveloppe laisse tout passer
            }
        }
        if (SUCCEEDED(result) && g_resized) {
            g_resized(this);
        }
        return result;
    }

    IDXGISwapChain4* const real_;
    std::atomic<ULONG> references_{1};
};

}  // namespace

bool wrap(IDXGISwapChain1** chain, ID3D12CommandQueue* queue) {
    const std::lock_guard lock(g_mutex);
    wait_idle();
    release_all();
    IDXGISwapChain4* real = nullptr;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    if (!chain || !*chain || !queue || FAILED((*chain)->QueryInterface(IID_PPV_ARGS(&real)))) {
        return false;
    }
    bool ok = SUCCEEDED(real->GetDesc1(&desc)) && desc.Format == kFormat && desc.BufferCount <= kMaxBuffers &&
              SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&g_device)));
    if (ok) {
        queue->AddRef();
        g_queue = queue;
        g_render_width = desc.Width;
        g_render_height = desc.Height;
        g_count = desc.BufferCount;
        g_flags = desc.Flags;
        ok = create_objects() && create_textures();
    }
    if (!ok) {
        diag::log("enveloppe impossible : préparation");
        release_all();
        real->Release();
        return false;
    }
    Wrapper* wrapper = new Wrapper(real);  // garde la référence obtenue ci-dessus
    (*chain)->Release();
    *chain = wrapper;
    g_owner = wrapper;
    return true;
}

void set_borderless(bool borderless) { g_borderless = borderless; }

void set_release_callbacks(void (*before)(), void (*after)()) {
    g_before_release = before;
    g_after_release = after;
}

void set_resized_callback(void (*callback)(IDXGISwapChain*)) { g_resized = callback; }

void shutdown() {
    const std::lock_guard lock(g_mutex);
    wait_idle();
    release_all();
}

}  // namespace proxy
