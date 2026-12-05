#include "view/debug_view.h"

#include <windows.h>

#include <d3dcompiler.h>

#include <atomic>
#include <cstring>
#include <mutex>

#include "diag/log.h"

namespace view {
namespace {

constexpr UINT kFrames = 3;  // command lists en vol
constexpr UINT kConstants = 19;

constexpr char kShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float4x4 reprojection;
    float2 target_size;
    uint mode;  // 1 profondeur, 2 mouvements, 3 mouvements sans caméra
};
Texture2D<float> depth_map : register(t0);

float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1);
}

float4 pixel(float4 position : SV_Position) : SV_Target {
    uint width, height;
    depth_map.GetDimensions(width, height);
    const float2 uv = position.xy / target_size;
    const float z = depth_map.Load(int3(uv * float2(width, height), 0));
    if (mode == 1) {
        // Distance à la caméra (plan proche 0,1) : clair = proche.
        const float distance = 0.1 / max(1.00001 - z, 1e-6);
        const float value = 1.0 / (1.0 + distance / 10.0);
        return float4(value.xxx, 1);
    }
    float2 motion = 0;
    if (mode == 2) {
        const float4 clip = mul(reprojection, float4(uv.x * 2 - 1, 1 - uv.y * 2, z, 1));
        const float2 previous = float2(clip.x, -clip.y) / clip.w * 0.5 + 0.5;
        motion = (previous - uv) * target_size;  // en pixels, vers l'image précédente
    }
    // Gris = immobile. Rouge/vert : déplacement horizontal/vertical, saturé à 16 pixels.
    return float4(0.5 + motion / 32.0, 0.5, 1);
}
)";

struct Frame {
    ID3D12CommandAllocator* allocator = nullptr;
    UINT64 fence_value = 0;
};

std::atomic<int> g_mode{0};

std::mutex g_mutex;
bool g_failed = false;
ID3D12Device* g_device = nullptr;
ID3D12Resource* g_depth = nullptr;  // notre copie, au repos en COPY_DEST
// Ancienne copie gardée un tour de plus : des command lists peuvent encore la référencer.
ID3D12Resource* g_retired_depth = nullptr;
D3D12_RESOURCE_DESC g_depth_desc{};
DXGI_FORMAT g_depth_view_format = DXGI_FORMAT_UNKNOWN;
bool g_depth_ready = false;
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState* g_pipeline = nullptr;
DXGI_FORMAT g_pipeline_format = DXGI_FORMAT_UNKNOWN;
ID3D12DescriptorHeap* g_srv_heap = nullptr;
ID3D12DescriptorHeap* g_rtv_heap = nullptr;
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
HANDLE g_event = nullptr;
UINT64 g_fence_value = 0;
Frame g_frames[kFrames];
UINT g_next_frame = 0;

template <typename T>
void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

bool fail(const char* step, HRESULT result) {
    diag::log("vue de contrôle désactivée : %s (0x%08lX)", step, static_cast<unsigned long>(result));
    g_failed = true;
    return false;
}

bool wait_for(UINT64 value) {
    if (g_fence->GetCompletedValue() >= value) {
        return true;
    }
    if (FAILED(g_fence->SetEventOnCompletion(value, g_event))) {
        return false;
    }
    return WaitForSingleObject(g_event, 200) == WAIT_OBJECT_0;
}

bool create_objects() {
    if (g_root) {
        return true;
    }
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameters[2] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, kConstants};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    const D3D12_ROOT_SIGNATURE_DESC root_desc{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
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
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kFrames,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    result = g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_srv_heap));
    if (FAILED(result)) {
        return fail("tas de textures", result);
    }
    heap = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kFrames, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    result = g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g_rtv_heap));
    if (FAILED(result)) {
        return fail("tas de cibles", result);
    }
    for (Frame& frame : g_frames) {
        result = g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator));
        if (FAILED(result)) {
            return fail("allocateur", result);
        }
    }
    result = g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_frames[0].allocator, nullptr,
                                         IID_PPV_ARGS(&g_list));
    if (FAILED(result)) {
        return fail("command list", result);
    }
    g_list->Close();
    result = g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence));
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (FAILED(result) || g_event == nullptr) {
        return fail("barrière de synchronisation", result);
    }
    return true;
}

bool create_pipeline(DXGI_FORMAT format) {
    if (g_pipeline && g_pipeline_format == format) {
        return true;
    }
    if (g_pipeline && !wait_for(g_fence_value)) {
        return false;
    }
    release(g_pipeline);
    ID3DBlob* vertex = nullptr;
    ID3DBlob* pixel = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "vertex", "vs_5_0", 0, 0,
                                &vertex, &errors);
    if (SUCCEEDED(result)) {
        release(errors);
        result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "pixel", "ps_5_0", 0, 0, &pixel,
                            &errors);
    }
    if (FAILED(result) && errors) {
        diag::log("shader : %s", static_cast<const char*>(errors->GetBufferPointer()));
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
        desc.RTVFormats[0] = format;
        desc.SampleDesc.Count = 1;
        result = g_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&g_pipeline));
    }
    release(vertex);
    release(pixel);
    release(errors);
    if (FAILED(result)) {
        return fail("pipeline", result);
    }
    g_pipeline_format = format;
    return true;
}

// Formats de profondeur reconnus : famille sans type pour la copie, format de lecture.
bool depth_formats(DXGI_FORMAT source, DXGI_FORMAT& storage, DXGI_FORMAT& read) {
    switch (source) {
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R24G8_TYPELESS:
            storage = DXGI_FORMAT_R24G8_TYPELESS;
            read = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            return true;
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_R32_TYPELESS:
            storage = DXGI_FORMAT_R32_TYPELESS;
            read = DXGI_FORMAT_R32_FLOAT;
            return true;
        default:
            return false;
    }
}

bool prepare_depth(const D3D12_RESOURCE_DESC& source) {
    DXGI_FORMAT storage, read;
    if (source.SampleDesc.Count != 1 || !depth_formats(source.Format, storage, read)) {
        return false;
    }
    if (g_depth && g_depth_desc.Width == source.Width && g_depth_desc.Height == source.Height &&
        g_depth_desc.Format == storage) {
        return true;
    }
    release(g_retired_depth);
    g_retired_depth = g_depth;
    g_depth = nullptr;
    g_depth_ready = false;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = source.Width;
    desc.Height = source.Height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = storage;
    desc.SampleDesc.Count = 1;
    const HRESULT result = g_device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&g_depth));
    if (FAILED(result)) {
        return fail("copie de profondeur", result);
    }
    g_depth_desc = desc;
    g_depth_view_format = read;
    return true;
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

}  // namespace

Mode mode() { return static_cast<Mode>(g_mode.load(std::memory_order_relaxed)); }

void set_mode(Mode value) {
    g_mode = static_cast<int>(value);
    static const char* const names[] = {"aucune", "profondeur", "mouvements"};
    diag::log("vue de contrôle : %s", names[static_cast<int>(value)]);
}

void cycle() { set_mode(static_cast<Mode>((g_mode.load() + 1) % 3)); }

void copy_depth(ID3D12GraphicsCommandList* list, const capture::dump::Calls& calls, ID3D12Resource* depth,
                D3D12_RESOURCE_STATES state) {
    const std::lock_guard lock(g_mutex);
    if (g_failed || depth == nullptr) {
        return;
    }
    if (g_device == nullptr && FAILED(depth->GetDevice(IID_PPV_ARGS(&g_device)))) {
        return;
    }
    if (!prepare_depth(depth->GetDesc())) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier = transition(depth, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    // Seul le plan 0 (profondeur) est transitionné et copié.
    barrier.Transition.Subresource = 0;
    calls.barrier(list, 1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = g_depth;
    target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = depth;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    calls.copy(list, &target, 0, 0, 0, &source, nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = state;
    calls.barrier(list, 1, &barrier);
    g_depth_ready = true;
}

void render(IDXGISwapChain* chain, ID3D12CommandQueue* queue, const float* reprojection) {
    const Mode current = mode();
    if (current == Mode::Off || queue == nullptr) {
        return;
    }
    const std::lock_guard lock(g_mutex);
    // Sans profondeur nouvelle (menu, chargement) l'image du jeu reste telle quelle.
    if (g_failed || !g_depth_ready || !create_objects()) {
        return;
    }
    g_depth_ready = false;

    IDXGISwapChain3* chain3 = nullptr;
    if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3)))) {
        return;
    }
    ID3D12Resource* back = nullptr;
    const HRESULT got = chain3->GetBuffer(chain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back));
    chain3->Release();
    if (FAILED(got)) {
        return;
    }
    const D3D12_RESOURCE_DESC back_desc = back->GetDesc();
    // Chaque list en vol a ses propres descripteurs : on n'attend que la sienne.
    const UINT index = g_next_frame;
    Frame& frame = g_frames[index];
    if (!create_pipeline(back_desc.Format) || !wait_for(frame.fence_value) || FAILED(frame.allocator->Reset()) ||
        FAILED(g_list->Reset(frame.allocator, g_pipeline))) {
        back->Release();
        return;
    }
    g_next_frame = (g_next_frame + 1) % kFrames;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = g_depth_view_format;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    const UINT srv_step = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const UINT rtv_step = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu = g_srv_heap->GetCPUDescriptorHandleForHeapStart();
    srv_cpu.ptr += static_cast<SIZE_T>(index) * srv_step;
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu = g_srv_heap->GetGPUDescriptorHandleForHeapStart();
    srv_gpu.ptr += static_cast<UINT64>(index) * srv_step;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtv_heap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtv_step;
    g_device->CreateShaderResourceView(g_depth, &srv, srv_cpu);
    g_device->CreateRenderTargetView(back, nullptr, rtv);

    const D3D12_RESOURCE_BARRIER enter[2] = {
        transition(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET),
        transition(g_depth, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
    g_list->ResourceBarrier(2, enter);
    g_list->SetGraphicsRootSignature(g_root);
    g_list->SetDescriptorHeaps(1, &g_srv_heap);
    struct {
        float reprojection[16];
        float size[2];
        UINT mode;
    } constants{};
    static_assert(sizeof(constants) == kConstants * 4);
    if (reprojection) {
        std::memcpy(constants.reprojection, reprojection, sizeof(constants.reprojection));
    }
    constants.size[0] = static_cast<float>(back_desc.Width);
    constants.size[1] = static_cast<float>(back_desc.Height);
    constants.mode = current == Mode::Depth ? 1 : (reprojection ? 2 : 3);
    g_list->SetGraphicsRoot32BitConstants(0, kConstants, &constants, 0);
    g_list->SetGraphicsRootDescriptorTable(1, srv_gpu);
    const D3D12_VIEWPORT viewport{0, 0, constants.size[0], constants.size[1], 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(back_desc.Width), static_cast<LONG>(back_desc.Height)};
    g_list->RSSetViewports(1, &viewport);
    g_list->RSSetScissorRects(1, &scissor);
    g_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_list->DrawInstanced(3, 1, 0, 0);
    const D3D12_RESOURCE_BARRIER leave[2] = {
        transition(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT),
        transition(g_depth, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
    g_list->ResourceBarrier(2, leave);
    const HRESULT closed = g_list->Close();
    if (SUCCEEDED(closed)) {
        ID3D12CommandList* lists[] = {g_list};
        queue->ExecuteCommandLists(1, lists);
        frame.fence_value = ++g_fence_value;
        queue->Signal(g_fence, g_fence_value);
    } else {
        fail("fermeture de la command list", closed);
    }
    // Aucune référence gardée : le jeu doit pouvoir redimensionner la swap chain.
    back->Release();
}

}  // namespace view
