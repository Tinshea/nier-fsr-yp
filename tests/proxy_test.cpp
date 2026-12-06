// Enveloppe de swap chain avec une vraie fenêtre et la vraie carte graphique : le « jeu » dessine dans les
// tampons intermédiaires, la vraie swap chain doit recevoir l'image à chaque présentation, y compris après un
// redimensionnement. Plus d'agrandissement ici (P2 : voir fsr/region.h). Argument : accepté mais inutilisé.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "diag/log.h"
#include "present/proxy.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

constexpr UINT kDisplayWidth = 960;
constexpr UINT kDisplayHeight = 540;
constexpr float kLeft[4] = {0.8f, 0.4f, 0.2f, 1};
constexpr float kRight[4] = {0.2f, 0.6f, 0.9f, 1};

int g_resized = 0;
void resized(IDXGISwapChain*) { ++g_resized; }

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = 0;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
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
        return SUCCEEDED(queue->Signal(fence.Get(), ++value)) &&
               SUCCEEDED(fence->SetEventOnCompletion(value, nullptr)) && SUCCEEDED(allocator->Reset()) &&
               SUCCEEDED(list->Reset(allocator.Get(), nullptr));
    }
};

// Compare deux pixels du vrai tampon d'affichage aux aplats attendus (à 4 niveaux sur 255 près).
bool shows_picture(Gpu& gpu, IDXGISwapChain3* chain, UINT width = kDisplayWidth, UINT height = kDisplayHeight) {
    // Le tampon qui vient d'être présenté.
    const UINT index = (chain->GetCurrentBackBufferIndex() + 2) % 3;
    ComPtr<ID3D12Resource> real;
    if (FAILED(chain->GetBuffer(index, IID_PPV_ARGS(&real)))) {
        return false;
    }
    const D3D12_RESOURCE_DESC desc = real->GetDesc();
    if (desc.Width != width || desc.Height != height) {
        return false;
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 size = 0;
    gpu.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = size;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> buffer;
    if (FAILED(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer)))) {
        return false;
    }
    auto barrier = transition(real.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = buffer.Get();
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = real.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gpu.list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    barrier = transition(real.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    gpu.list->ResourceBarrier(1, &barrier);
    void* data = nullptr;
    if (!gpu.run() || FAILED(buffer->Map(0, nullptr, &data))) {
        return false;
    }
    bool ok = true;
    const auto check = [&](UINT x, UINT y, const float* expected) {
        const auto* pixel = static_cast<const unsigned char*>(data) + y * footprint.Footprint.RowPitch + x * 4;
        std::printf("  pixel %u,%u : %u %u %u\n", x, y, pixel[0], pixel[1], pixel[2]);
        for (int c = 0; c < 3; ++c) {
            ok = ok && std::fabs(pixel[c] - expected[c] * 255) <= 4;
        }
    };
    check(width / 4, height / 2, kLeft);
    check(3 * width / 4, height - 8, kRight);  // coin bas : toute la surface est couverte
    buffer->Unmap(0, nullptr);
    return ok;
}

// Une image du « jeu » : deux aplats dans le tampon qu'on lui donne.
int frame(Gpu& gpu, IDXGISwapChain3* chain, UINT width, UINT height, UINT& index) {
    index = chain->GetCurrentBackBufferIndex();
    ComPtr<ID3D12Resource> buffer;
    CHECK(SUCCEEDED(chain->GetBuffer(index, IID_PPV_ARGS(&buffer))));
    const D3D12_RESOURCE_DESC desc = buffer->GetDesc();
    CHECK(desc.Width == width && desc.Height == height);
    ComPtr<ID3D12DescriptorHeap> heap;
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    CHECK(SUCCEEDED(gpu.device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = heap->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateRenderTargetView(buffer.Get(), nullptr, rtv);
    auto barrier = transition(buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    gpu.list->ResourceBarrier(1, &barrier);
    const D3D12_RECT left{0, 0, static_cast<LONG>(width / 2), static_cast<LONG>(height)};
    const D3D12_RECT right{static_cast<LONG>(width / 2), 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    gpu.list->ClearRenderTargetView(rtv, kLeft, 1, &left);
    gpu.list->ClearRenderTargetView(rtv, kRight, 1, &right);
    barrier = transition(buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    gpu.list->ResourceBarrier(1, &barrier);
    CHECK(gpu.run());
    return 0;
}

}  // namespace

int main(int argc, char**) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc >= 1);
    ComPtr<ID3D12Debug> debug;
    const bool layer = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    if (layer) {
        debug->EnableDebugLayer();
    }
    std::printf("couche de debogage : %s\n", layer ? "oui" : "non");

    Gpu gpu;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu.device))));
    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(gpu.device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&gpu.queue))));
    CHECK(SUCCEEDED(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gpu.allocator))));
    CHECK(SUCCEEDED(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, gpu.allocator.Get(), nullptr,
                                                  IID_PPV_ARGS(&gpu.list))));
    CHECK(SUCCEEDED(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpu.fence))));

    // Fenêtre jamais affichée, dont la zone cliente fait la taille « d'écran ».
    RECT area{0, 0, kDisplayWidth, kDisplayHeight};
    CHECK(AdjustWindowRect(&area, WS_POPUP, FALSE));
    const HWND window = CreateWindowExW(0, L"STATIC", L"proxy", WS_POPUP, 0, 0, area.right - area.left,
                                        area.bottom - area.top, nullptr, nullptr, nullptr, nullptr);
    CHECK(window != nullptr);

    DXGI_SWAP_CHAIN_DESC1 wanted{};
    wanted.Width = kDisplayWidth;
    wanted.Height = kDisplayHeight;
    wanted.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    wanted.SampleDesc.Count = 1;
    wanted.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    wanted.BufferCount = 3;
    wanted.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;  // relu après Present

    ComPtr<IDXGIFactory4> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    ComPtr<IDXGISwapChain1> chain1;
    CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(gpu.queue.Get(), window, &wanted, nullptr, nullptr, &chain1)));
    proxy::set_resized_callback(&resized);
    ComPtr<IDXGISwapChain3> real_chain;
    CHECK(SUCCEEDED(chain1.As(&real_chain)));
    IDXGISwapChain1* wrapped = chain1.Detach();
    CHECK(proxy::wrap(&wrapped, gpu.queue.Get()));
    ComPtr<IDXGISwapChain3> chain;
    CHECK(SUCCEEDED(wrapped->QueryInterface(IID_PPV_ARGS(&chain))));
    wrapped->Release();
    CHECK(static_cast<IDXGISwapChain*>(chain.Get()) != static_cast<IDXGISwapChain*>(real_chain.Get()));

    std::printf("copie\n");
    UINT index = 0;
    for (int i = 0; i < 6; ++i) {
        CHECK(frame(gpu, chain.Get(), kDisplayWidth, kDisplayHeight, index) == 0);
        CHECK(index == static_cast<UINT>(i % 3));
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        CHECK(shows_picture(gpu, real_chain.Get()));
    }

    std::printf("redimensionnement\n");
    const int before = g_resized;
    CHECK(SUCCEEDED(chain->ResizeBuffers(0, 480, 270, DXGI_FORMAT_UNKNOWN, 0)));
    CHECK(g_resized > before);
    for (int i = 0; i < 4; ++i) {
        CHECK(frame(gpu, chain.Get(), 480, 270, index) == 0);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        CHECK(shows_picture(gpu, real_chain.Get(), 480, 270));
    }

    chain.Reset();
    real_chain.Reset();
    proxy::shutdown();
    std::printf("proxy : ok\n");
    return 0;
}
