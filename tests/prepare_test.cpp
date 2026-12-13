// fsr::prepare_only sur la carte graphique logicielle (WARP) : profondeur et mouvements donnés à la génération d'images,
// à la taille de la scène puis 1,5 fois plus petits. Chaque point doit venir d'un vrai point de la scène, avec le
// mouvement de ce point-là. Argument : chemin de amd_fidelityfx_dx12.dll (chargée, jamais appelée).
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "diag/log.h"
#include "fsr/upscaler.h"

#define CHECK(condition)                                      \
    if (!(condition)) {                                       \
        std::printf("ligne %d : %s\n", __LINE__, #condition); \
        return 1;                                             \
    }

using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT kWidth = 384, kHeight = 240, kStep = 8;
fsr::Prepared g_prepared{};
unsigned g_calls = 0;
void on_prepared(const fsr::Prepared& prepared) {
    g_prepared = prepared;
    ++g_calls;
}
// Profondeur de la scène : des carreaux de 8 points, tous différents de leurs voisins.
float scene_depth(UINT x, UINT y) { return 0.5f + static_cast<float>((x / kStep * 7 + y / kStep * 13) % 61) / 128; }
}  // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    diag::open_log();
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    constexpr auto kDirect = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(kDirect, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, kDirect, allocator.Get(), nullptr, IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
    UINT64 value = 0;
    const auto run = [&] {
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        return SUCCEEDED(queue->Signal(fence.Get(), ++value)) && SUCCEEDED(fence->SetEventOnCompletion(value, nullptr)) &&
               SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(), nullptr));
    };
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    constexpr auto kColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    ComPtr<ID3D12Resource> color, depth;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kColorState, nullptr,
                                                    IID_PPV_ARGS(&color))));
    desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&depth))));
    ComPtr<ID3D12DescriptorHeap> views;
    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&views))));
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = views->GetCPUDescriptorHandleForHeapStart();
    device->CreateDepthStencilView(depth.Get(), nullptr, dsv);
    for (UINT y = 0; y < kHeight; y += kStep) {
        for (UINT x = 0; x < kWidth; x += kStep) {
            const D3D12_RECT rect{static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + kStep),
                                  static_cast<LONG>(y + kStep)};
            list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, scene_depth(x, y), 0, 1, &rect);
        }
    }
    CHECK(run());

    D3D12_HEAP_PROPERTIES back_heap{};
    back_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    constexpr UINT kPitch = (kWidth * 4 + 255) & ~255u;
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = UINT64{kPitch} * kHeight * 2;
    buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> back;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&back_heap, D3D12_HEAP_FLAG_NONE, &buffer,
                                                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back))));

    fsr::set_library(std::wstring(argv[1], argv[1] + std::strlen(argv[1])));
    fsr::set_prepared_callback(&on_prepared);
    // Image d'avant : agrandie de 10 %, décalée, et d'autant plus que le point est loin (dépend de la profondeur).
    camera::Motion motion{};
    float* m = motion.reprojection;
    m[0] = m[5] = 1.1f;
    m[2] = 0.2f;  // x += 0,2 z
    m[4 + 3] = 0.05f;
    m[10] = m[15] = 1;
    motion.near_plane = 0.1f;
    motion.far_plane = 10000;
    motion.fov_y = 0.87f;
    motion.continuous = true;

    const auto half = [](UINT16 h) {  // flottant 16 bits
        const int exponent = h >> 10 & 31;
        const float fraction = static_cast<float>(h & 1023) / 1024;
        const float v = exponent ? std::ldexp(1 + fraction, exponent - 15) : std::ldexp(fraction, -14);
        return h >> 15 ? -v : v;
    };
    for (const float coarse : {1.0f, 1.5f, 1.0f}) {
        fsr::Inputs inputs{list.Get(), color.Get(), kColorState, depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, 0, 0,
                           motion, 16.7f, false};
        inputs.coarse = coarse;
        g_calls = 0;
        CHECK(fsr::prepare_only(inputs) && g_calls == 1);
        const UINT width = g_prepared.width, height = g_prepared.height;
        CHECK(width == static_cast<UINT>(kWidth / coarse) && height == static_cast<UINT>(kHeight / coarse));
        ID3D12Resource* const textures[2] = {g_prepared.depth, g_prepared.motion};
        constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        for (UINT i = 0; i < 2; ++i) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Transition = {textures[i], 0, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE};
            list->ResourceBarrier(1, &barrier);
            D3D12_TEXTURE_COPY_LOCATION to{back.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            to.PlacedFootprint = {UINT64{kPitch} * kHeight * i,
                                  {i ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R32_FLOAT, kWidth, kHeight, 1, kPitch}};
            const D3D12_TEXTURE_COPY_LOCATION from{textures[i], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(1, &barrier);
        }
        CHECK(run());
        const unsigned char* data = nullptr;
        CHECK(SUCCEEDED(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<unsigned char**>(&data)))));
        float worst = 0;
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const UINT sx = static_cast<UINT>((static_cast<float>(x) + 0.5f) * coarse);
                const UINT sy = static_cast<UINT>((static_cast<float>(y) + 0.5f) * coarse);
                float z;
                UINT16 moved[2];
                std::memcpy(&z, data + y * kPitch + x * 4, 4);
                std::memcpy(moved, data + kPitch * kHeight + y * kPitch + x * 4, 4);
                CHECK(std::fabs(z - scene_depth(sx, sy)) < 1e-6f);
                // En fraction de l'écran : la même valeur qu'un calcul en pleine taille pour ce point de la scène.
                const float u = (static_cast<float>(sx) + 0.5f) / kWidth, v = (static_cast<float>(sy) + 0.5f) / kHeight;
                const float bx = (u * 2 - 1) * 1.1f + 0.2f * z, by = (1 - v * 2) * 1.1f + 0.05f;
                const float wanted[2] = {(bx * 0.5f + 0.5f - u) * static_cast<float>(width),
                                         (-by * 0.5f + 0.5f - v) * static_cast<float>(height)};
                for (int k = 0; k < 2; ++k) worst = (std::max)(worst, std::fabs(half(moved[k]) - wanted[k]));
            }
        }
        back->Unmap(0, nullptr);
        std::printf("réduction %.1f : %ux%u, écart de mouvement au plus %.4f pixel\n", coarse, width, height, worst);
        CHECK(worst < 0.04f);  // arrondi du flottant 16 bits autour de 40 pixels
    }
    ComPtr<ID3D12InfoQueue> messages;
    if (SUCCEEDED(device.As(&messages))) {
        for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            messages->GetMessage(i, nullptr, &size);
            std::vector<char> data(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(data.data());
            messages->GetMessage(i, message, &size);
            if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
                std::printf("%s\n", message->pDescription);
                return 1;
            }
        }
        std::printf("vérificateur de Windows : aucune erreur\n");
    }
    fsr::shutdown();
    std::printf("ok\n");
    return 0;
}
