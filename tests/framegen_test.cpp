// Génération d'images avec la vraie bibliothèque FidelityFX, sur une fenêtre cachée : création de la swap
// chain, préparation par image, présentation, coupure, redimensionnement, arrêt.
// Usage : framegen_test <chemin de amd_fidelityfx_dx12.dll>.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "diag/log.h"
#include "fsr/framegen.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

constexpr UINT kWidth = 1280;
constexpr UINT kHeight = 720;

bool make_texture(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_STATES state,
                  ComPtr<ID3D12Resource>& texture) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                     IID_PPV_ARGS(&texture)));
}

}  // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    diag::open_log();
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    ComPtr<ID3D12CommandQueue> queue;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    ComPtr<ID3D12CommandAllocator> allocator;
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
    UINT64 value = 0;

    const HWND window = CreateWindowExW(0, L"STATIC", L"framegen", WS_POPUP, 0, 0, kWidth, kHeight, nullptr, nullptr,
                                        nullptr, nullptr);
    CHECK(window != nullptr);
    ComPtr<IDXGIFactory4> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    framegen::set_library(std::wstring(argv[1], argv[1] + std::strlen(argv[1])));
    ComPtr<IDXGISwapChain1> chain;
    CHECK(framegen::create_swap_chain(factory.Get(), queue.Get(), window, desc, nullptr, &chain));
    CHECK(!framegen::creating());
    ComPtr<IDXGISwapChain4> chain4;
    CHECK(SUCCEEDED(chain.As(&chain4)));

    ComPtr<ID3D12Resource> depth, motion;
    constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    CHECK(make_texture(device.Get(), 640, 360, DXGI_FORMAT_R32_FLOAT, kRead, depth));
    CHECK(make_texture(device.Get(), 640, 360, DXGI_FORMAT_R16G16_FLOAT, kRead, motion));

    const auto frame = [&](bool scene, bool reset) {
        const HRESULT reset_allocator = allocator->Reset();
        if (FAILED(reset_allocator) || FAILED(list->Reset(allocator.Get(), nullptr))) {
            std::printf("reset 0x%08lX\n", static_cast<unsigned long>(reset_allocator));
            return false;
        }
        if (scene) {
            camera::Motion camera{};
            camera.near_plane = 0.1f;
            camera.far_plane = 10000;
            camera.fov_y = 0.8f;
            camera.continuous = true;
            camera.right[0] = camera.up[1] = 1;
            camera.forward[2] = -1;
            framegen::prepare({list.Get(), depth.Get(), motion.Get(), 640, 360, 0.25f, -0.25f, camera, 8.0f, reset});
        }
        const HRESULT closed = list->Close();
        if (FAILED(closed)) {
            std::printf("close 0x%08lX\n", static_cast<unsigned long>(closed));
            return false;
        }
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        // Comme le jeu : le tampon courant est demandé avant chaque présentation (FidelityFX le crée là).
        {
            ComPtr<ID3D12Resource> back;
            if (FAILED(chain4->GetBuffer(chain4->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)))) {
                std::printf("tampon refusé");
                return false;
            }
        }
        framegen::present();
        const HRESULT presented = chain4->Present(0, 0);
        if (FAILED(presented)) {
            std::printf("Present 0x%08lX\n", static_cast<unsigned long>(presented));
            return false;
        }
        if (FAILED(queue->Signal(fence.Get(), ++value)) || FAILED(fence->SetEventOnCompletion(value, nullptr))) {
            return false;
        }
        const HRESULT removed = device->GetDeviceRemovedReason();
        if (FAILED(removed)) {
            std::printf("device perdu 0x%08lX\n", static_cast<unsigned long>(removed));
        }
        return SUCCEEDED(removed);
    };

    framegen::set_enabled(false);
    CHECK(frame(true, false));
    CHECK(framegen::take_generated() == 0);
    framegen::set_enabled(true);
    for (int i = 0; i < 30; ++i) {
        CHECK(frame(true, i == 0));
    }
    CHECK(framegen::take_generated() == 29);  // la première image après coupure ne s'interpole pas
    CHECK(frame(false, false));               // menu : rien à générer
    CHECK(framegen::take_generated() == 0);
    for (int i = 0; i < 5; ++i) {
        CHECK(frame(true, false));
    }
    CHECK(framegen::take_generated() == 5);

    // La fenêtre change de taille : le contexte suit.
    CHECK(SUCCEEDED(chain4->ResizeBuffers(0, 1600, 900, DXGI_FORMAT_UNKNOWN, 0)));
    for (int i = 0; i < 10; ++i) {
        CHECK(frame(true, false));
    }
    CHECK(framegen::take_generated() >= 9);
    std::printf("attentes servies : %u\n", framegen::take_waits());

    framegen::set_enabled(false);
    CHECK(frame(true, false));
    framegen::stop();
    chain4.Reset();
    chain.Reset();
    framegen::release_swap_chain();
    DestroyWindow(window);
    return 0;
}
