// Dessine la vue de contrôle sur une vraie swap chain (WARP) et relit les pixels.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <utility>

#include "view/debug_view.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

constexpr UINT kWidth = 320;
constexpr UINT kHeight = 200;

void STDMETHODCALLTYPE barrier_call(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* b) {
    list->ResourceBarrier(count, b);
}

void STDMETHODCALLTYPE copy_call(ID3D12GraphicsCommandList* list, const D3D12_TEXTURE_COPY_LOCATION* target, UINT x,
                                 UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* source, const D3D12_BOX* box) {
    list->CopyTextureRegion(target, x, y, z, source, box);
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;

    bool run() {
        if (FAILED(list->Close())) {
            return false;
        }
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        return wait();
    }
    bool wait() {
        return SUCCEEDED(queue->Signal(fence.Get(), ++value)) &&
               SUCCEEDED(fence->SetEventOnCompletion(value, nullptr));
    }
    bool reset() { return SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(), nullptr)); }
};

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // La couche de débogage, si Windows la fournit, signale toute erreur d'usage de D3D12.
    ComPtr<ID3D12Debug> debug;
    const bool layer = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    if (layer) {
        debug->EnableDebugLayer();
    }
    std::printf("couche de debogage : %s\n", layer ? "oui" : "non");

    ComPtr<IDXGIFactory4> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    Gpu gpu;
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu.device))));
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(gpu.device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&gpu.queue))));
    CHECK(SUCCEEDED(
        gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gpu.allocator))));
    CHECK(SUCCEEDED(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, gpu.allocator.Get(), nullptr,
                                                  IID_PPV_ARGS(&gpu.list))));
    CHECK(SUCCEEDED(gpu.list->Close()));
    CHECK(SUCCEEDED(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpu.fence))));

    HWND window = CreateWindowW(L"STATIC", L"vue", WS_OVERLAPPEDWINDOW, 0, 0, kWidth, kHeight, nullptr, nullptr,
                                nullptr, nullptr);
    CHECK(window);
    DXGI_SWAP_CHAIN_DESC1 chain_desc{};
    chain_desc.Width = kWidth;
    chain_desc.Height = kHeight;
    chain_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    chain_desc.SampleDesc.Count = 1;
    chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain_desc.BufferCount = 4;
    chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain1;
    CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(gpu.queue.Get(), window, &chain_desc, nullptr, nullptr, &chain1)));
    ComPtr<IDXGISwapChain3> chain;
    CHECK(SUCCEEDED(chain1.As(&chain)));

    // Profondeur du même format que le jeu, effacée à une valeur connue (distance 10 -> 0,99001).
    constexpr float kDepth = 0.99001f;
    D3D12_HEAP_PROPERTIES default_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC depth_desc{};
    depth_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depth_desc.Width = kWidth;
    depth_desc.Height = kHeight;
    depth_desc.DepthOrArraySize = 1;
    depth_desc.MipLevels = 1;
    depth_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depth_desc.SampleDesc.Count = 1;
    depth_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = depth_desc.Format;
    clear.DepthStencil.Depth = kDepth;
    ComPtr<ID3D12Resource> depth;
    CHECK(SUCCEEDED(gpu.device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &depth_desc,
                                                        D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                        IID_PPV_ARGS(&depth))));
    D3D12_DESCRIPTOR_HEAP_DESC dsv_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    CHECK(SUCCEEDED(gpu.device->CreateDescriptorHeap(&dsv_desc, IID_PPV_ARGS(&dsv_heap))));
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateDepthStencilView(depth.Get(), nullptr, dsv);

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 size = 0;
    ComPtr<ID3D12Resource> back0;
    CHECK(SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&back0))));
    const D3D12_RESOURCE_DESC back_desc = back0->GetDesc();
    back0.Reset();
    gpu.device->GetCopyableFootprints(&back_desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);
    D3D12_HEAP_PROPERTIES readback_heap{};
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = size;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    CHECK(SUCCEEDED(gpu.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&readback))));

    // Dessine une image avec le mode demandé et rend la couleur du pixel central.
    const auto draw = [&](view::Mode mode, const float* reprojection, int rgb[3]) -> bool {
        view::set_mode(mode);
        const capture::dump::Calls calls{&barrier_call, &copy_call};
        if (!gpu.reset()) {
            return false;
        }
        gpu.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, kDepth, 0, 0, nullptr);
        view::copy_depth(gpu.list.Get(), calls, depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE);
        if (!gpu.run()) {
            return false;
        }
        const UINT index = chain->GetCurrentBackBufferIndex();
        view::render(chain.Get(), gpu.queue.Get(), reprojection);
        ComPtr<ID3D12Resource> back;
        if (!gpu.wait() || FAILED(chain->GetBuffer(index, IID_PPV_ARGS(&back))) || !gpu.reset()) {
            return false;
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = back.Get();
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        gpu.list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION target{};
        target.pResource = readback.Get();
        target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint = footprint;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = back.Get();
        gpu.list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        gpu.list->ResourceBarrier(1, &barrier);
        if (!gpu.run()) {
            return false;
        }
        unsigned char* data = nullptr;
        if (FAILED(readback->Map(0, nullptr, reinterpret_cast<void**>(&data)))) {
            return false;
        }
        const unsigned char* pixel = data + (kHeight / 2) * footprint.Footprint.RowPitch + (kWidth / 2) * 4;
        for (int i = 0; i < 3; ++i) {
            rgb[i] = pixel[i];
        }
        readback->Unmap(0, nullptr);
        return SUCCEEDED(chain->Present(0, 0));
    };

    // Affiche les erreurs signalées par la couche de débogage.
    const auto report_errors = [&]() -> int {
        ComPtr<ID3D12InfoQueue> messages;
        int errors = 0;
        if (layer && SUCCEEDED(gpu.device.As(&messages))) {
            for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
                SIZE_T length = 0;
                messages->GetMessage(i, nullptr, &length);
                auto* message = static_cast<D3D12_MESSAGE*>(std::malloc(length));
                messages->GetMessage(i, message, &length);
                if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
                    std::printf("erreur D3D12 : %s\n", message->pDescription);
                    ++errors;
                }
                std::free(message);
            }
        }
        return errors;
    };

    int rgb[3];
    // Distance 10 : valeur 1 / (1 + 10/10) = 0,5.
    if (!draw(view::Mode::Depth, nullptr, rgb)) {
        report_errors();
        std::printf("retrait : 0x%08lX\n", static_cast<unsigned long>(gpu.device->GetDeviceRemovedReason()));
        return 1;
    }
    std::printf("profondeur : %d %d %d\n", rgb[0], rgb[1], rgb[2]);
    CHECK(std::abs(rgb[0] - 128) <= 3 && rgb[0] == rgb[1] && rgb[1] == rgb[2]);

    float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    CHECK(draw(view::Mode::Motion, identity, rgb));
    std::printf("immobile : %d %d %d\n", rgb[0], rgb[1], rgb[2]);
    CHECK(std::abs(rgb[0] - 128) <= 1 && std::abs(rgb[1] - 128) <= 1);

    // Décalage de +0,05 en clip x = 8 pixels sur 320 : rouge = 0,5 + 8/32 = 0,75.
    float shifted[16] = {1, 0, 0, 0.05f, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 6; ++i) {  // plus d'images que de command lists en vol
        CHECK(draw(view::Mode::Motion, shifted, rgb));
    }
    std::printf("decalage : %d %d %d\n", rgb[0], rgb[1], rgb[2]);
    CHECK(std::abs(rgb[0] - 191) <= 2 && std::abs(rgb[1] - 128) <= 1);

    CHECK(SUCCEEDED(gpu.device->GetDeviceRemovedReason()));
    CHECK(report_errors() == 0);
    CHECK(gpu.wait());  // la dernière présentation doit être terminée avant de tout détruire
    DestroyWindow(window);
    return 0;
}
