#include "present/proxy.h"

#include <windows.h>

#include <d3dcompiler.h>

#include <atomic>
#include <cmath>
#include <mutex>

#include "diag/log.h"
#include "fsr/list_state.h"
#include "fsr/upscaler.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace proxy {
namespace {

namespace slot = hooks::slot;

constexpr UINT kMaxBuffers = 8;
constexpr auto kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kPresent = D3D12_RESOURCE_STATE_PRESENT;

// Étirement bilinéaire, quand FSR n'a rien à reconstruire.
constexpr char kStretch[] = R"(
Texture2D<float4> source : register(t0);
RWTexture2D<unorm float4> target : register(u0);
SamplerState linear_clamp : register(s0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    float width, height;
    target.GetDimensions(width, height);
    target[id.xy] = source.SampleLevel(linear_clamp, (float2(id.xy) + 0.5) / float2(width, height), 0);
}
)";

using GetBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, REFIID, void**);
using GetDescFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using GetDesc1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, DXGI_SWAP_CHAIN_DESC1*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                              IUnknown* const*);

std::recursive_mutex g_mutex;
IUnknown* g_identity = nullptr;  // swap chain suivie ; aucune référence gardée
ID3D12CommandQueue* g_queue = nullptr;
ID3D12Device* g_device = nullptr;
UINT g_render_width = 0;
UINT g_render_height = 0;
UINT g_display_width = 0;
UINT g_display_height = 0;
std::atomic<bool> g_active{false};
UINT g_count = 0;
ID3D12Resource* g_proxies[kMaxBuffers]{};  // au repos en PRESENT, comme les vrais tampons
ID3D12Resource* g_output = nullptr;        // taille d'affichage, au repos en UAV
ID3D12DescriptorHeap* g_heap = nullptr;    // par tampon : une SRV (intermédiaire) et une UAV (sortie)
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState* g_pipeline = nullptr;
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

bool is_ours(IUnknown* chain) {
    if (!g_identity || !chain) {
        return false;
    }
    IUnknown* identity = nullptr;
    if (FAILED(chain->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&identity)))) {
        return false;
    }
    const bool same = identity == g_identity;
    identity->Release();
    return same;
}

void wait_for(UINT64 value) {
    if (g_fence && g_fence->GetCompletedValue() < value) {
        g_fence->SetEventOnCompletion(value, nullptr);
    }
}

// Tout ce que la file a reçu, travail du jeu compris.
void wait_idle() {
    if (g_queue && g_fence && SUCCEEDED(g_queue->Signal(g_fence, ++g_value))) {
        wait_for(g_value);
    }
}

void release_textures() {
    for (ID3D12Resource*& buffer : g_proxies) {
        release(buffer);
    }
    release(g_output);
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

bool create_textures() {
    release_textures();
    for (UINT i = 0; i < g_count; ++i) {
        g_proxies[i] = create_texture(g_render_width, g_render_height, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kPresent);
    }
    g_output = create_texture(g_display_width, g_display_height, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bool ok = g_output != nullptr;
    for (UINT i = 0; i < g_count; ++i) {
        ok = ok && g_proxies[i] != nullptr;
    }
    if (!ok) {
        release_textures();
        return false;
    }
    const UINT step = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE handle = g_heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < g_count; ++i) {
        g_device->CreateShaderResourceView(g_proxies[i], nullptr, handle);
        handle.ptr += step;
        g_device->CreateUnorderedAccessView(g_output, nullptr, nullptr, handle);
        handle.ptr += step;
    }
    return true;
}

bool create_pipeline() {
    D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
                                        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable = {2, ranges};
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    const D3D12_ROOT_SIGNATURE_DESC root{1, &parameter, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob* blob = nullptr;
    HRESULT result = D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(result)) {
        result = g_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g_root));
    }
    release(blob);
    if (SUCCEEDED(result)) {
        result = D3DCompile(kStretch, sizeof(kStretch) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob,
                            nullptr);
    }
    if (SUCCEEDED(result)) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = g_root;
        desc.CS = {blob->GetBufferPointer(), blob->GetBufferSize()};
        result = g_device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&g_pipeline));
    }
    release(blob);
    return SUCCEEDED(result);
}

bool create_objects() {
    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * kMaxBuffers,
                                          D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (!create_pipeline() || FAILED(g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_heap))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) {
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
    release(g_heap);
    release(g_pipeline);
    release(g_root);
    release(g_device);
    release(g_queue);
    g_identity = nullptr;
    g_active = false;
    g_value = 0;
    for (UINT64& value : g_submitted) {
        value = 0;
    }
}

HRESULT STDMETHODCALLTYPE get_buffer_hook(IDXGISwapChain* self, UINT index, REFIID riid, void** buffer) {
    {
        const std::lock_guard lock(g_mutex);
        if (g_active && is_ours(self)) {
            if (index >= g_count || !g_proxies[index] || !buffer) {
                return DXGI_ERROR_INVALID_CALL;
            }
            return g_proxies[index]->QueryInterface(riid, buffer);
        }
    }
    return hooks::original_of<GetBufferFn>(self, slot::kSwapChainGetBuffer)(self, index, riid, buffer);
}

HRESULT STDMETHODCALLTYPE get_desc_hook(IDXGISwapChain* self, DXGI_SWAP_CHAIN_DESC* desc) {
    const HRESULT result = hooks::original_of<GetDescFn>(self, slot::kSwapChainGetDesc)(self, desc);
    const std::lock_guard lock(g_mutex);
    if (SUCCEEDED(result) && g_active && is_ours(self)) {
        desc->BufferDesc.Width = g_render_width;
        desc->BufferDesc.Height = g_render_height;
    }
    return result;
}

HRESULT STDMETHODCALLTYPE get_desc1_hook(IDXGISwapChain1* self, DXGI_SWAP_CHAIN_DESC1* desc) {
    const HRESULT result = hooks::original_of<GetDesc1Fn>(self, slot::kSwapChainGetDesc1)(self, desc);
    const std::lock_guard lock(g_mutex);
    if (SUCCEEDED(result) && g_active && is_ours(self)) {
        desc->Width = g_render_width;
        desc->Height = g_render_height;
    }
    return result;
}

// Le jeu change la taille ou le nombre de tampons. `call` transmet à la vraie swap chain.
template <typename Call>
HRESULT resize(IDXGISwapChain* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, Call call) {
    bool ours;
    HRESULT result;
    {
        const std::lock_guard lock(g_mutex);
        ours = is_ours(self);
        if (!ours) {
            return call(width, height);
        }
        wait_idle();
        IDXGISwapChain1* chain = nullptr;
        DXGI_SWAP_CHAIN_DESC1 now{};
        HWND window = nullptr;
        if (SUCCEEDED(self->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&chain)))) {
            hooks::original_of<GetDesc1Fn>(chain, slot::kSwapChainGetDesc1)(chain, &now);
            chain->GetHwnd(&window);
            chain->Release();
        }
        DXGI_SWAP_CHAIN_DESC1 wanted = now;
        wanted.Width = width;
        wanted.Height = height;
        wanted.Format = format == DXGI_FORMAT_UNKNOWN ? now.Format : format;
        UINT display_width = 0;
        UINT display_height = 0;
        const bool scaled = display_size(window, wanted, display_width, display_height);
        // Les intermédiaires sont libérés avant : le jeu a rendu ses références.
        release_textures();
        g_active = false;
        result = call(scaled ? display_width : width, scaled ? display_height : height);
        if (SUCCEEDED(result) && scaled) {
            g_render_width = width;
            g_render_height = height;
            g_display_width = display_width;
            g_display_height = display_height;
            g_count = count ? count : now.BufferCount;
            if (g_count <= kMaxBuffers && create_textures()) {
                g_active = true;
                diag::log("agrandissement : rendu %ux%u, affichage %ux%u", width, height, display_width,
                          display_height);
            } else {
                diag::log("agrandissement impossible : tampons intermédiaires");
                result = call(width, height);
            }
        } else if (SUCCEEDED(result)) {
            diag::log("agrandissement arrêté : le jeu dessine à la taille de la fenêtre");
        }
    }
    if (SUCCEEDED(result) && g_resized) {
        g_resized(self);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE resize_hook(IDXGISwapChain* self, UINT count, UINT width, UINT height, DXGI_FORMAT format,
                                      UINT flags) {
    return resize(self, count, width, height, format, [&](UINT w, UINT h) {
        return hooks::original_of<ResizeFn>(self, slot::kSwapChainResizeBuffers)(self, count, w, h, format, flags);
    });
}

HRESULT STDMETHODCALLTYPE resize1_hook(IDXGISwapChain3* self, UINT count, UINT width, UINT height, DXGI_FORMAT format,
                                       UINT flags, const UINT* masks, IUnknown* const* queues) {
    return resize(self, count, width, height, format, [&](UINT w, UINT h) {
        return hooks::original_of<Resize1Fn>(self, slot::kSwapChainResizeBuffers1)(self, count, w, h, format, flags,
                                                                                   masks, queues);
    });
}

void patch(IDXGISwapChain1* chain) {
    hooks::patch_vtable(chain, slot::kSwapChainGetBuffer, reinterpret_cast<void*>(&get_buffer_hook));
    hooks::patch_vtable(chain, slot::kSwapChainGetDesc, reinterpret_cast<void*>(&get_desc_hook));
    hooks::patch_vtable(chain, slot::kSwapChainGetDesc1, reinterpret_cast<void*>(&get_desc1_hook));
    hooks::patch_vtable(chain, slot::kSwapChainResizeBuffers, reinterpret_cast<void*>(&resize_hook));
    IDXGISwapChain3* chain3 = nullptr;
    if (SUCCEEDED(chain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3)))) {
        hooks::patch_vtable(chain3, slot::kSwapChainResizeBuffers1, reinterpret_cast<void*>(&resize1_hook));
        chain3->Release();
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

void record(UINT index, ID3D12Resource* real) {
    ID3D12Resource* source = g_proxies[index];
    D3D12_RESOURCE_BARRIER barrier = transition(source, kPresent, kRead);
    g_list->ResourceBarrier(1, &barrier);
    if (!fsr::upscale(g_list, source, g_output)) {
        const UINT step = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_GPU_DESCRIPTOR_HANDLE table = g_heap->GetGPUDescriptorHandleForHeapStart();
        table.ptr += static_cast<UINT64>(index) * 2 * step;
        g_list->SetDescriptorHeaps(1, &g_heap);
        g_list->SetComputeRootSignature(g_root);
        g_list->SetPipelineState(g_pipeline);
        g_list->SetComputeRootDescriptorTable(0, table);
        g_list->Dispatch((g_display_width + 7) / 8, (g_display_height + 7) / 8, 1);
    }
    const D3D12_RESOURCE_BARRIER to_copy[] = {
        transition(g_output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
        transition(real, kPresent, D3D12_RESOURCE_STATE_COPY_DEST),
    };
    g_list->ResourceBarrier(2, to_copy);
    g_list->CopyResource(real, g_output);
    const D3D12_RESOURCE_BARRIER back[] = {
        transition(g_output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        transition(real, D3D12_RESOURCE_STATE_COPY_DEST, kPresent),
        transition(source, kRead, kPresent),
    };
    g_list->ResourceBarrier(3, back);
}

}  // namespace

bool display_size(HWND window, const DXGI_SWAP_CHAIN_DESC1& wanted, UINT& width, UINT& height) {
    RECT client{};
    if (!window || wanted.Format != kFormat || wanted.SampleDesc.Count != 1 || !wanted.Width || !wanted.Height ||
        !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) {
        return false;
    }
    width = static_cast<UINT>(client.right);
    height = static_cast<UINT>(client.bottom);
    const float stretch_x = static_cast<float>(width) / static_cast<float>(wanted.Width);
    const float stretch_y = static_cast<float>(height) / static_cast<float>(wanted.Height);
    return stretch_x > 1.05f && stretch_y > 1.05f && std::fabs(stretch_x - stretch_y) < 0.02f * stretch_x;
}

bool attach(IDXGISwapChain1* chain, ID3D12CommandQueue* queue, UINT render_width, UINT render_height) {
    const std::lock_guard lock(g_mutex);
    wait_idle();
    release_all();
    DXGI_SWAP_CHAIN_DESC1 desc{};
    if (!chain || !queue || FAILED(chain->GetDesc1(&desc)) || desc.BufferCount > kMaxBuffers ||
        FAILED(queue->GetDevice(IID_PPV_ARGS(&g_device)))) {
        return false;
    }
    queue->AddRef();
    g_queue = queue;
    g_render_width = render_width;
    g_render_height = render_height;
    g_display_width = desc.Width;
    g_display_height = desc.Height;
    g_count = desc.BufferCount;
    const bool scaled = render_width < desc.Width || render_height < desc.Height;
    bool ok = create_objects();
    if (ok && scaled) {
        ok = create_textures();
    }
    if (!ok || FAILED(chain->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&g_identity)))) {
        diag::log("agrandissement impossible : préparation");
        release_all();
        return false;
    }
    g_identity->Release();  // seule l'adresse sert
    patch(chain);
    g_active = scaled;
    if (scaled) {
        diag::log("agrandissement : rendu %ux%u, affichage %ux%u", render_width, render_height, desc.Width,
                  desc.Height);
    }
    return true;
}

void set_resized_callback(void (*callback)(IDXGISwapChain*)) { g_resized = callback; }

void present(IDXGISwapChain* chain) {
    const std::lock_guard lock(g_mutex);
    if (!g_active || !is_ours(chain)) {
        return;
    }
    IDXGISwapChain3* chain3 = nullptr;
    if (FAILED(chain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3)))) {
        return;
    }
    const UINT index = chain3->GetCurrentBackBufferIndex();
    chain3->Release();
    ID3D12Resource* real = nullptr;
    if (index >= g_count ||
        FAILED(hooks::original_of<GetBufferFn>(chain, slot::kSwapChainGetBuffer)(chain, index, IID_PPV_ARGS(&real)))) {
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

bool active(UINT& render_width, UINT& render_height, UINT& display_width, UINT& display_height) {
    if (!g_active) {
        return false;
    }
    const std::lock_guard lock(g_mutex);
    render_width = g_render_width;
    render_height = g_render_height;
    display_width = g_display_width;
    display_height = g_display_height;
    return true;
}

void shutdown() {
    const std::lock_guard lock(g_mutex);
    wait_idle();
    release_all();
}

}  // namespace proxy
