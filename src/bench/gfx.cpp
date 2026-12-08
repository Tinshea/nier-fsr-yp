#include "bench/gfx.h"

#include <windows.h>

#include <vector>

#include "imgui.h"
#include "imgui_impl_dx12.h"

namespace bench::gfx {
namespace {

constexpr int kFrames = 4;
constexpr UINT kDescriptors = 64;  // font atlas pages

ID3D12Device* g_device = nullptr;
ID3D12CommandQueue* g_queue = nullptr;
ID3D12DescriptorHeap* g_srv = nullptr;
ID3D12DescriptorHeap* g_rtv = nullptr;
ID3D12CommandAllocator* g_allocators[kFrames] = {};
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
HANDLE g_event = nullptr;
UINT64 g_value = 0;
UINT64 g_submitted[kFrames] = {};
int g_frame = 0;
UINT g_descriptor_size = 0;
std::vector<UINT> g_free;
bool g_ready = false;

void allocate(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
    const UINT index = g_free.empty() ? 0 : g_free.back();
    if (!g_free.empty()) g_free.pop_back();
    cpu->ptr = g_srv->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(index) * g_descriptor_size;
    gpu->ptr = g_srv->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<UINT64>(index) * g_descriptor_size;
}

void release(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    g_free.push_back(static_cast<UINT>((cpu.ptr - g_srv->GetCPUDescriptorHandleForHeapStart().ptr) / g_descriptor_size));
}

void wait_for(UINT64 value) {
    if (g_fence && g_fence->GetCompletedValue() < value && SUCCEEDED(g_fence->SetEventOnCompletion(value, g_event))) {
        WaitForSingleObject(g_event, 2000);
    }
}

template <typename T>
void drop(T*& object) {
    if (object) object->Release();
    object = nullptr;
}

bool create_objects() {
    D3D12_DESCRIPTOR_HEAP_DESC srv{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescriptors,
                                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC rtv{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(g_device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&g_srv))) ||
        FAILED(g_device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&g_rtv)))) {
        return false;
    }
    for (ID3D12CommandAllocator*& allocator : g_allocators) {
        if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) {
            return false;
        }
    }
    if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocators[0], nullptr,
                                           IID_PPV_ARGS(&g_list))) ||
        FAILED(g_list->Close()) || FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) {
        return false;
    }
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_descriptor_size = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_free.clear();
    for (UINT i = kDescriptors; i > 0; --i) g_free.push_back(i - 1);
    return g_event != nullptr;
}

}  // namespace

bool init(ID3D12CommandQueue* queue, DXGI_FORMAT format, const void* font, int font_size) {
    if (g_ready) return true;
    if (!queue || FAILED(queue->GetDevice(IID_PPV_ARGS(&g_device)))) return false;
    queue->AddRef();
    g_queue = queue;
    if (!create_objects()) {
        shutdown();
        return false;
    }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // never write imgui.ini next to the game
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad |
                      ImGuiConfigFlags_NoMouseCursorChange;
    io.ConfigNavCursorVisibleAlways = true;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    if (font && font_size > 0) {
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(font), font_size, 20.0f, &config);
    }
    ImGui_ImplDX12_InitInfo info;
    info.Device = g_device;
    info.CommandQueue = g_queue;
    info.NumFramesInFlight = kFrames;
    info.RTVFormat = format;
    info.SrvDescriptorHeap = g_srv;
    info.SrvDescriptorAllocFn = &allocate;
    info.SrvDescriptorFreeFn = &release;
    if (!ImGui_ImplDX12_Init(&info)) {
        ImGui::DestroyContext();
        shutdown();
        return false;
    }
    g_ready = true;
    return true;
}

bool ready() { return g_ready; }

void wait_idle() {
    for (UINT64 value : g_submitted) wait_for(value);
}

void shutdown() {
    wait_idle();
    if (g_ready) {
        ImGui_ImplDX12_Shutdown();
        ImGui::DestroyContext();
        g_ready = false;
    }
    drop(g_list);
    for (ID3D12CommandAllocator*& allocator : g_allocators) drop(allocator);
    drop(g_fence);
    drop(g_srv);
    drop(g_rtv);
    drop(g_queue);
    drop(g_device);
    if (g_event) CloseHandle(g_event);
    g_event = nullptr;
    g_value = 0;
    for (UINT64& value : g_submitted) value = 0;
}

void new_frame(float width, float height) {
    ImGui_ImplDX12_NewFrame();
    ImGui::GetIO().DisplaySize = ImVec2(width, height);
    ImGui::NewFrame();
}

void discard() { ImGui::EndFrame(); }

bool render(ID3D12Resource* target, D3D12_RESOURCE_STATES state, bool clear) {
    ImGui::Render();
    if (!g_ready || !target) return false;
    const int frame = g_frame;
    g_frame = (g_frame + 1) % kFrames;
    wait_for(g_submitted[frame]);
    if (FAILED(g_allocators[frame]->Reset()) || FAILED(g_list->Reset(g_allocators[frame], nullptr))) return false;
    const D3D12_CPU_DESCRIPTOR_HANDLE view = g_rtv->GetCPUDescriptorHandleForHeapStart();
    g_device->CreateRenderTargetView(target, nullptr, view);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = target;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = state;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g_list->ResourceBarrier(1, &barrier);
    g_list->OMSetRenderTargets(1, &view, FALSE, nullptr);
    if (clear) {
        const float transparent[4] = {};
        g_list->ClearRenderTargetView(view, transparent, 0, nullptr);
    }
    g_list->SetDescriptorHeaps(1, &g_srv);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_list);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = state;
    g_list->ResourceBarrier(1, &barrier);
    if (FAILED(g_list->Close())) return false;
    ID3D12CommandList* lists[] = {g_list};
    g_queue->ExecuteCommandLists(1, lists);
    if (SUCCEEDED(g_queue->Signal(g_fence, ++g_value))) g_submitted[frame] = g_value;
    return true;
}

}  // namespace bench::gfx
