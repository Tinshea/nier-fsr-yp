// Agrandissement avec une vraie fenêtre et la vraie carte graphique : le « jeu » dessine petit, la vraie
// swap chain doit recevoir l'image agrandie, par étirement puis par FSR, avant et après un redimensionnement.
// Argument : chemin de amd_fidelityfx_dx12.dll.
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
#include "fsr/upscaler.h"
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

// Une image du « jeu » : deux aplats dans le tampon qu'on lui donne, puis la présentation.
int frame(Gpu& gpu, IDXGISwapChain3* chain, UINT width, UINT height, ID3D12Resource* depth, bool upscale_with_fsr,
          int number, UINT& index) {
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
    if (upscale_with_fsr) {
        camera::Motion motion{};
        motion.reprojection[0] = motion.reprojection[5] = motion.reprojection[10] = motion.reprojection[15] = 1;
        motion.near_plane = 0.1f;
        motion.far_plane = 10000;
        motion.fov_y = 0.87f;
        motion.continuous = number > 0;
        const fsr::Inputs inputs{gpu.list.Get(), nullptr, D3D12_RESOURCE_STATE_COMMON, depth,
                                 D3D12_RESOURCE_STATE_DEPTH_WRITE, 0, 0, motion, 16.7f, number == 0};
        // La taille d'affichage est connue depuis les images précédentes.
        CHECK(fsr::prepare(inputs));
    }
    CHECK(gpu.run());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc == 2);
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
    wanted.Width = 640;
    wanted.Height = 360;
    wanted.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    wanted.SampleDesc.Count = 1;
    wanted.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    wanted.BufferCount = 3;
    wanted.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;  // relu après Present
    UINT width = 0;
    UINT height = 0;
    CHECK(proxy::display_size(window, wanted, width, height) && width == kDisplayWidth && height == kDisplayHeight);
    DXGI_SWAP_CHAIN_DESC1 other = wanted;
    other.Width = kDisplayWidth;
    other.Height = kDisplayHeight;
    CHECK(!proxy::display_size(window, other, width, height));  // même taille : rien à agrandir
    other.Height = 360;
    other.Width = 480;
    CHECK(!proxy::display_size(window, other, width, height));  // autres proportions
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    CHECK(GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor));
    other.Width = static_cast<UINT>(monitor.rcMonitor.right - monitor.rcMonitor.left);
    other.Height = static_cast<UINT>(monitor.rcMonitor.bottom - monitor.rcMonitor.top);
    CHECK(!proxy::candidate(window, other));
    other.Width = other.Width * 2 / 3;
    other.Height = other.Height * 2 / 3;
    CHECK(proxy::candidate(window, other));

    // Comme le jeu : la fenêtre est d'abord plus petite que l'image demandée.
    const auto size_window = [&](UINT w, UINT h) {
        return SetWindowPos(window, nullptr, 0, 0, static_cast<int>(w), static_cast<int>(h),
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
    };
    CHECK(size_window(480, 270));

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

    // Le jeu ne voit que la taille de rendu.
    DXGI_SWAP_CHAIN_DESC seen{};
    CHECK(SUCCEEDED(chain->GetDesc(&seen)) && seen.BufferDesc.Width == 640 && seen.BufferDesc.Height == 360);
    DXGI_SWAP_CHAIN_DESC1 seen1{};
    CHECK(SUCCEEDED(chain->GetDesc1(&seen1)) && seen1.Width == 640 && seen1.Height == 360);

    // Une profondeur à la taille de rendu, pour FSR.
    const auto make_depth = [&](UINT w, UINT h, ComPtr<ID3D12Resource>& depth) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        return SUCCEEDED(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                             D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr,
                                                             IID_PPV_ARGS(depth.ReleaseAndGetAddressOf())));
    };
    ComPtr<ID3D12Resource> depth;
    CHECK(make_depth(640, 360, depth));

    std::printf("fenetre petite : copie\n");
    UINT index = 0;
    UINT rw, rh, dw, dh;
    for (int i = 0; i < 4; ++i) {
        CHECK(frame(gpu, chain.Get(), 640, 360, nullptr, false, i, index) == 0);
        CHECK(index == static_cast<UINT>(i % 3));
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        CHECK(!proxy::active(rw, rh, dw, dh));
        CHECK(shows_picture(gpu, real_chain.Get(), 640, 360));
    }

    // La fenêtre prend sa taille définitive : la vraie swap chain suit, le jeu ne voit rien.
    CHECK(size_window(kDisplayWidth, kDisplayHeight));
    std::printf("etirement\n");
    for (int i = 0; i < 5; ++i) {
        CHECK(frame(gpu, chain.Get(), 640, 360, nullptr, false, i, index) == 0);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        CHECK(shows_picture(gpu, real_chain.Get()));
        CHECK(proxy::active(rw, rh, dw, dh) && rw == 640 && dw == kDisplayWidth);
        DXGI_SWAP_CHAIN_DESC1 now{};
        CHECK(SUCCEEDED(chain->GetDesc1(&now)) && now.Width == 640);
        CHECK(SUCCEEDED(real_chain->GetDesc1(&now)) && now.Width == kDisplayWidth);
    }

    // Relevé d'images : demandé par un fichier, écrit après 12 images.
    const std::wstring folder = diag::directory();
    const HANDLE flag = CreateFileW((folder + L"nier_fsr_dump.flag").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    0, nullptr);
    CHECK(flag != INVALID_HANDLE_VALUE);
    CloseHandle(flag);
    for (int i = 0; i < 45; ++i) {
        CHECK(frame(gpu, chain.Get(), 640, 360, nullptr, false, i, index) == 0);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
    }
    const auto size_of = [&](const wchar_t* name) -> unsigned long long {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        return GetFileAttributesExW((folder + name).c_str(), GetFileExInfoStandard, &data) ? data.nFileSizeLow : 0;
    };
    CHECK(size_of(L"nier_fsr_dump_00_entree.bmp") == 54 + 640 * 3 * 360);
    CHECK(size_of(L"nier_fsr_dump_11_sortie.bmp") == 54 + kDisplayWidth * 3 * kDisplayHeight);
    for (unsigned i = 0; i < 12; ++i) {
        for (const wchar_t* kind : {L"entree", L"sortie"}) {
            wchar_t name[64];
            swprintf_s(name, L"nier_fsr_dump_%02u_%s.bmp", i, kind);
            CHECK(DeleteFileW((folder + name).c_str()));
        }
    }

    fsr::set_library(std::wstring(argv[1], argv[1] + std::strlen(argv[1])));
    UINT64 frequency = 0;
    CHECK(SUCCEEDED(gpu.queue->GetTimestampFrequency(&frequency)));
    fsr::set_timestamp_frequency(frequency);
    const int versions[] = {3, 4};
    for (const int version : versions) {
        std::printf("FSR %d\n", version);
        fsr::set_version(version);
        for (int i = 0; i < 20; ++i) {
            CHECK(frame(gpu, chain.Get(), 640, 360, depth.Get(), true, i, index) == 0);
            CHECK(SUCCEEDED(chain->Present(0, 0)));
            if (i == 19) {
                CHECK(shows_picture(gpu, real_chain.Get()));
            }
            CHECK(!fsr::failed());
        }
        const fsr::Cost cost = fsr::take_cost();
        std::printf("  cout %.2f ms (preparation %.2f, FSR %.2f), %u mesures\n", cost.total(), cost.prepare, cost.fsr,
                    cost.samples);
        CHECK(cost.samples > 0);
    }

    // Le jeu change de résolution de rendu, puis revient à la taille de la fenêtre.
    CHECK(SUCCEEDED(chain->ResizeBuffers(3, 480, 270, DXGI_FORMAT_R8G8B8A8_UNORM, 0)));
    CHECK(g_resized == 1);
    CHECK(SUCCEEDED(chain->GetDesc1(&seen1)) && seen1.Width == 480 && seen1.Height == 270);
    CHECK(make_depth(480, 270, depth));
    std::printf("apres redimensionnement\n");
    for (int i = 1; i < 8; ++i) {
        CHECK(frame(gpu, chain.Get(), 480, 270, depth.Get(), true, i, index) == 0);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        if (i == 7) {
            CHECK(shows_picture(gpu, real_chain.Get()));
        }
    }
    CHECK(SUCCEEDED(chain->ResizeBuffers(3, kDisplayWidth, kDisplayHeight, DXGI_FORMAT_R8G8B8A8_UNORM, 0)));
    CHECK(!proxy::active(rw, rh, dw, dh));
    CHECK(frame(gpu, chain.Get(), kDisplayWidth, kDisplayHeight, nullptr, false, 0, index) == 0);
    CHECK(SUCCEEDED(chain->Present(0, 0)));
    CHECK(shows_picture(gpu, real_chain.Get()));

    ComPtr<ID3D12InfoQueue> info;
    if (layer && SUCCEEDED(gpu.device.As(&info))) {
        int errors = 0;
        const UINT64 count = info->GetNumStoredMessages();
        for (UINT64 i = 0; i < count; ++i) {
            SIZE_T length = 0;
            info->GetMessage(i, nullptr, &length);
            std::vector<char> storage(length);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (SUCCEEDED(info->GetMessage(i, message, &length)) &&
                message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR && errors++ < 10) {
                std::printf("D3D12 : %s\n", message->pDescription);
            }
        }
        CHECK(errors == 0);
    }
    chain.Reset();
    real_chain.Reset();
    proxy::shutdown();
    fsr::shutdown();
    DestroyWindow(window);
    return 0;
}
