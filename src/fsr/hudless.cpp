#include "fsr/hudless.h"

#include <windows.h>

#include <d3dcompiler.h>

#include <atomic>
#include <mutex>

#include "diag/log.h"

namespace hudless {
namespace {

constexpr UINT kFrames = 3;  // command lists en vol

constexpr char kShader[] = R"(
Texture2D<float4> source : register(t0);
float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1);
}
float4 pixel(float4 position : SV_Position) : SV_Target {
    return float4(saturate(source.Load(int3(position.xy, 0)).rgb), 1);
}
)";

std::mutex g_mutex;
ID3D12Device* g_device = nullptr;
ID3D12Resource* g_copy = nullptr;  // R11G11B10F, au repos en PIXEL_SHADER_RESOURCE
std::atomic<ID3D12Resource*> g_outputs[2] = {};
UINT g_buffers = 1;
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState* g_pipeline = nullptr;
ID3D12DescriptorHeap* g_srv_heap = nullptr;
ID3D12DescriptorHeap* g_rtv_heap = nullptr;
ID3D12CommandAllocator* g_allocators[kFrames] = {};
UINT64 g_allocator_fence[kFrames] = {};
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
HANDLE g_event = nullptr;
UINT64 g_fence_value = 0;
UINT g_next = 0;
UINT g_width = 0;
UINT g_height = 0;
std::atomic<bool> g_pending{false};  // une copie de cette image attend sa conversion

template <typename T>
void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                  D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

ID3D12Resource* make_texture(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = g_width;
    desc.Height = g_height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = format;
    ID3D12Resource* resource = nullptr;
    g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state,
                                      (flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) ? &clear : nullptr,
                                      IID_PPV_ARGS(&resource));
    return resource;
}

bool wait_for(UINT64 value) {
    if (!g_fence || g_fence->GetCompletedValue() >= value) {
        return true;
    }
    if (FAILED(g_fence->SetEventOnCompletion(value, g_event))) {
        return false;
    }
    return WaitForSingleObject(g_event, 500) == WAIT_OBJECT_0;
}

bool fail(const char* step, HRESULT result) {
    diag::log("P5 : conversion de l'image sans interface impossible : %s (0x%08lX)", step,
              static_cast<unsigned long>(result));
    return false;
}

void destroy_locked() {
    g_pending = false;
    wait_for(g_fence_value);
    for (std::atomic<ID3D12Resource*>& output : g_outputs) {
        output = nullptr;
    }
    release(g_pipeline);
    release(g_root);
    release(g_srv_heap);
    release(g_rtv_heap);
    release(g_list);
    for (ID3D12CommandAllocator*& allocator : g_allocators) {
        release(allocator);
    }
    release(g_fence);
    if (g_event) {
        CloseHandle(g_event);
        g_event = nullptr;
    }
    release(g_copy);
    g_device = nullptr;
    // La prochaine barrière repart de zéro : garder les anciens numéros ferait attendre 500 ms à chaque image (b4_s67).
    g_fence_value = 0;
    for (UINT64& value : g_allocator_fence) {
        value = 0;
    }
    g_next = 0;
}

bool create_pipeline() {
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable = {1, &range};
    const D3D12_ROOT_SIGNATURE_DESC root_desc{1, &parameter, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob* blob = nullptr;
    HRESULT result = D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(result)) {
        result = g_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g_root));
    }
    release(blob);
    if (FAILED(result)) {
        return fail("signature racine", result);
    }
    ID3DBlob* vertex = nullptr;
    ID3DBlob* pixel = nullptr;
    ID3DBlob* errors = nullptr;
    result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "vertex", "vs_5_0", 0, 0, &vertex,
                        &errors);
    if (SUCCEEDED(result)) {
        release(errors);
        result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "pixel", "ps_5_0", 0, 0, &pixel,
                            &errors);
    }
    if (FAILED(result) && errors) {
        diag::log("P5 : shader : %s", static_cast<const char*>(errors->GetBufferPointer()));
    }
    if (SUCCEEDED(result)) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = g_root;
        desc.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
        desc.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        result = g_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&g_pipeline));
    }
    release(vertex);
    release(pixel);
    release(errors);
    return SUCCEEDED(result) || fail("pipeline", result);
}

}  // namespace

bool create(ID3D12Device* device, UINT width, UINT height, UINT buffers) {
    const std::lock_guard lock(g_mutex);
    buffers = buffers > 1 ? 2 : 1;
    if (g_outputs[0].load() && g_device == device && g_width == width && g_height == height && g_buffers == buffers) {
        return true;
    }
    destroy_locked();
    g_device = device;
    g_buffers = buffers;
    g_width = width;
    g_height = height;
    g_copy = make_texture(DXGI_FORMAT_R11G11B10_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                          D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12Resource* outputs[2] = {};
    bool made = g_copy != nullptr;
    for (UINT i = 0; i < buffers; ++i) {
        outputs[i] = make_texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        made = made && outputs[i] != nullptr;
    }
    if (!made) {
        release(outputs[0]);
        release(outputs[1]);
        destroy_locked();
        return fail("textures", E_FAIL);
    }
    HRESULT result = S_OK;
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    result = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_srv_heap));
    if (SUCCEEDED(result)) {
        heap = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, buffers, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        result = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_rtv_heap));
    }
    for (UINT i = 0; i < kFrames && SUCCEEDED(result); ++i) {
        result = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_allocators[i]));
    }
    if (SUCCEEDED(result)) {
        result = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[0], nullptr,
                                           IID_PPV_ARGS(&g_list));
    }
    if (SUCCEEDED(result)) {
        g_list->Close();
        result = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence));
        g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (g_event == nullptr) {
            result = E_FAIL;
        }
    }
    if (FAILED(result) || !create_pipeline()) {
        release(outputs[0]);
        release(outputs[1]);
        const HRESULT code = result;
        destroy_locked();
        return FAILED(code) ? fail("objets de conversion", code) : false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device->CreateShaderResourceView(g_copy, &srv, g_srv_heap->GetCPUDescriptorHandleForHeapStart());
    const UINT rtv_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT i = 0; i < buffers; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * rtv_step;
        device->CreateRenderTargetView(outputs[i], nullptr, rtv);
        g_outputs[i] = outputs[i];
    }
    return true;
}

void destroy() {
    const std::lock_guard lock(g_mutex);
    if (g_outputs[0].load()) {
        ID3D12Resource* kept[2] = {g_outputs[0].load(), g_outputs[1].load()};
        destroy_locked();
        for (ID3D12Resource* output : kept) {
            if (output) {
                output->Release();
            }
        }
    }
}

ID3D12Resource* output(unsigned long long frame) { return g_outputs[g_buffers > 1 ? frame & 1 : 0].load(); }

bool record_copy(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES state) {
    ID3D12Resource* copy = g_copy;
    if (!list || !image || !copy || !g_outputs[0].load()) {
        return false;
    }
    const D3D12_RESOURCE_DESC wanted = copy->GetDesc();
    const D3D12_RESOURCE_DESC given = image->GetDesc();
    if (given.Format != wanted.Format || given.Width != wanted.Width || given.Height != wanted.Height) {
        return false;
    }
    D3D12_RESOURCE_BARRIER before[2] = {transition(image, state, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                        transition(copy, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                   D3D12_RESOURCE_STATE_COPY_DEST)};
    list->ResourceBarrier(2, before);
    list->CopyResource(copy, image);
    D3D12_RESOURCE_BARRIER after[2] = {transition(image, D3D12_RESOURCE_STATE_COPY_SOURCE, state),
                                       transition(copy, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
    list->ResourceBarrier(2, after);
    g_pending = true;
    return true;
}

bool convert(ID3D12CommandQueue* queue, unsigned long long frame) {
    if (!queue || !g_pending.exchange(false)) {
        return false;
    }
    const std::lock_guard lock(g_mutex);
    const UINT which = g_buffers > 1 ? static_cast<UINT>(frame & 1) : 0;
    ID3D12Resource* output = g_outputs[which].load();
    if (!output) {
        return false;
    }
    const UINT index = g_next;
    if (!wait_for(g_allocator_fence[index]) || FAILED(g_allocators[index]->Reset()) ||
        FAILED(g_list->Reset(g_allocators[index], g_pipeline))) {
        return false;
    }
    g_next = (g_next + 1) % kFrames;
    const D3D12_RESOURCE_BARRIER enter = transition(output, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET);
    g_list->ResourceBarrier(1, &enter);
    g_list->SetGraphicsRootSignature(g_root);
    g_list->SetDescriptorHeaps(1, &g_srv_heap);
    g_list->SetGraphicsRootDescriptorTable(0, g_srv_heap->GetGPUDescriptorHandleForHeapStart());
    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(g_width), static_cast<float>(g_height), 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(g_width), static_cast<LONG>(g_height)};
    g_list->RSSetViewports(1, &viewport);
    g_list->RSSetScissorRects(1, &scissor);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtv_heap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(which) * g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_list->DrawInstanced(3, 1, 0, 0);
    const D3D12_RESOURCE_BARRIER leave = transition(output, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    g_list->ResourceBarrier(1, &leave);
    if (FAILED(g_list->Close())) {
        return false;
    }
    ID3D12CommandList* lists[] = {g_list};
    queue->ExecuteCommandLists(1, lists);
    g_allocator_fence[index] = ++g_fence_value;
    queue->Signal(g_fence, g_fence_value);
    return true;
}

}  // namespace hudless
