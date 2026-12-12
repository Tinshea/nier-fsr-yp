// Lance le vrai FSR sur la carte graphique avec une image connue (deux aplats), puis relit la scène :
// le résultat doit rester la même image, sans erreur D3D12.
// Arguments : chemin de amd_fidelityfx_dx12.dll, puis éventuellement « largeur hauteur images » pour
// mesurer le coût de FSR 3.1 et FSR 4 sans couche de débogage.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "fsr/upscaler.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

UINT kWidth = 640;
UINT kHeight = 360;
int kFrames = 24;

// Un canal flottant sans signe : 5 bits d'exposant, `bits` de mantisse.
float channel(UINT value, int bits) {
    const int exponent = static_cast<int>(value >> bits);
    const float mantissa = static_cast<float>(value & ((1u << bits) - 1)) / static_cast<float>(1u << bits);
    return exponent == 0 ? std::ldexp(mantissa, -14) : std::ldexp(1 + mantissa, exponent - 15);
}

int g_prepared = 0;
UINT g_prepared_width = 0;
bool g_prepared_maps = false;
void on_prepared(const fsr::Prepared& in) {
    ++g_prepared;
    g_prepared_width = in.width;
    g_prepared_maps = in.depth && in.motion && in.jitter_x == 0 && in.jitter_y == 0;
}

bool close_to(float value, float expected) { return std::fabs(value - expected) < 0.05f * expected + 0.01f; }

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc == 2 || argc == 5);
    const bool bench = argc == 5;
    if (bench) {
        kWidth = static_cast<UINT>(std::atoi(argv[2]));
        kHeight = static_cast<UINT>(std::atoi(argv[3]));
        kFrames = std::atoi(argv[4]);
    }
    ComPtr<ID3D12Debug> debug;
    const bool layer = !bench && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    if (layer) {
        debug->EnableDebugLayer();
    }
    std::printf("couche de debogage : %s\n", layer ? "oui" : "non");

    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    ComPtr<ID3D12CommandAllocator> allocator;
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
    UINT64 value = 0;
    const auto run = [&] {
        if (FAILED(list->Close())) {
            return false;
        }
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        return SUCCEEDED(queue->Signal(fence.Get(), ++value)) &&
               SUCCEEDED(fence->SetEventOnCompletion(value, nullptr)) && SUCCEEDED(allocator->Reset()) &&
               SUCCEEDED(list->Reset(allocator.Get(), nullptr));
    };

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    // Mêmes états que dans le jeu : couleur lisible par les shaders de pixel, profondeur en écriture.
    constexpr auto kColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    ComPtr<ID3D12Resource> color;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kColorState, nullptr,
                                                    IID_PPV_ARGS(&color))));
    desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    ComPtr<ID3D12Resource> depth;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&depth))));

    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap))));
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&dsv_heap))));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, rtv);
    device->CreateDepthStencilView(depth.Get(), nullptr, dsv);

    const auto transition = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = color.Get();
        barrier.Transition.Subresource = 0;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        list->ResourceBarrier(1, &barrier);
    };

    fsr::set_library(std::wstring(argv[1], argv[1] + std::strlen(argv[1])));
    constexpr float kLeft[4] = {0.5f, 0.25f, 0.125f, 1};
    constexpr float kRight[4] = {0.1f, 0.4f, 0.8f, 1};
    camera::Motion motion{};
    motion.reprojection[0] = motion.reprojection[5] = motion.reprojection[10] = motion.reprojection[15] = 1;
    motion.near_plane = 0.1f;
    motion.far_plane = 10000;
    motion.fov_y = 0.87f;

    UINT64 frequency = 0;
    CHECK(SUCCEEDED(queue->GetTimestampFrequency(&frequency)));
    fsr::set_timestamp_frequency(frequency);
    fsr::set_prepared_callback(&on_prepared);
    // Préparation seule (génération d'images sans FSR), puis FSR 3.1, puis FSR 4, qui remplace le contexte du premier en
    // cours de route, puis la préparation seule de nouveau.
    const int versions[] = {0, 3, 4, 0};
    for (int pass = 0; pass < 4; ++pass) {
    const bool alone = versions[pass] == 0;
    if (!alone) fsr::set_version(versions[pass]);
    g_prepared = 0;
    for (int frame = 0; frame < kFrames; ++frame) {
        transition(kColorState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_RECT left{0, 0, static_cast<LONG>(kWidth / 2), static_cast<LONG>(kHeight)};
        const D3D12_RECT right{static_cast<LONG>(kWidth / 2), 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
        list->ClearRenderTargetView(rtv, kLeft, 1, &left);
        list->ClearRenderTargetView(rtv, kRight, 1, &right);
        list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.99f, 0, 0, nullptr);
        transition(D3D12_RESOURCE_STATE_RENDER_TARGET, kColorState);
        motion.continuous = frame > 0;
        const fsr::Inputs inputs{list.Get(), color.Get(), kColorState, depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                 0, 0, motion, 16.7f, frame == 0};
        CHECK(alone ? fsr::prepare_only(inputs) : fsr::dispatch(inputs));
        CHECK(!fsr::failed());
        CHECK(run());
    }
    const fsr::Cost cost = fsr::take_cost();
    std::printf("FSR %d en %ux%u : %.2f ms (preparation %.2f, FSR %.2f, recopie %.2f), %u mesures\n",
                versions[pass], kWidth, kHeight, cost.total(), cost.prepare, cost.fsr, cost.copy, cost.samples);
    CHECK(cost.samples > 0);
    CHECK(g_prepared == kFrames && g_prepared_width == kWidth && g_prepared_maps);
    ID3D12Resource* upscaled = nullptr;
    D3D12_RESOURCE_STATES upscaled_state{};
    CHECK(fsr::take_upscaled(list.Get(), upscaled, upscaled_state) == !alone);  // seul FSR réécrit la scène
    CHECK(!alone || cost.fsr < 0.05);
    // Les ratios des modes, tels que FidelityFX les donne (region::ratio_for_mode doit être identique).
    {
        const float expected[5] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
        for (int mode = 0; mode < 5; ++mode) {
            float ratio = 0;
            CHECK(fsr::quality_ratio(mode, ratio));
            CHECK(std::fabs(ratio - expected[mode]) < 0.001f);
        }
        std::printf("ratios des modes : identiques à FidelityFX\n");
    }
    }

    // Relecture de la scène.
    const D3D12_RESOURCE_DESC color_desc = color->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 size = 0;
    device->GetCopyableFootprints(&color_desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);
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
    ComPtr<ID3D12Resource> buffer;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                                                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer))));
    transition(kColorState, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = buffer.Get();
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = color.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    CHECK(run());

    void* data = nullptr;
    CHECK(SUCCEEDED(buffer->Map(0, nullptr, &data)));
    const auto pixel = [&](UINT x, UINT y, const float* expected) {
        UINT packed;
        std::memcpy(&packed, static_cast<const char*>(data) + y * footprint.Footprint.RowPitch + x * 4, 4);
        const float r = channel(packed & 0x7FF, 6);
        const float g = channel((packed >> 11) & 0x7FF, 6);
        const float b = channel(packed >> 22, 5);
        std::printf("pixel %u,%u : %.3f %.3f %.3f (attendu %.3f %.3f %.3f)\n", x, y, r, g, b, expected[0], expected[1],
                    expected[2]);
        return close_to(r, expected[0]) && close_to(g, expected[1]) && close_to(b, expected[2]);
    };
    CHECK(pixel(kWidth / 4, kHeight / 2, kLeft));
    CHECK(pixel(3 * kWidth / 4, kHeight / 3, kRight));
    CHECK(pixel(kWidth / 2 - 8, 20, kLeft));
    CHECK(pixel(kWidth / 2 + 8, kHeight - 20, kRight));
    buffer->Unmap(0, nullptr);

    ComPtr<ID3D12InfoQueue> info;
    if (layer && SUCCEEDED(device.As(&info))) {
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
    fsr::shutdown();
    return 0;
}
