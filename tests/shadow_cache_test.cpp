// Ombres lointaines à tour de rôle, sans dessin réel : quels dessins sont sautés, et quel bloc de constantes est branché.
// Chaque fil garde ses réponses pour ne pas prendre de verrou à chaque appel : elles ne doivent pas survivre à l'image.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <thread>

#include "capture/constants.h"
#include "diag/log.h"
#include "fsr/pipeline_memo.h"
#include "fsr/shadow_cache.h"
#include "fsr/shadow_schedule.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                                  \
    do {                                                                  \
        if (!(condition)) {                                               \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition);   \
            std::exit(1);                                                 \
        }                                                                 \
    } while (0)

namespace {

constexpr UINT kSide = 2048;
ComPtr<ID3D12Device> device;

ComPtr<ID3D12Resource> square(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = kSide;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> out;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                    nullptr, IID_PPV_ARGS(&out))));
    return out;
}

// Une réponse gardée vaut pour un pipeline et une version, même si deux pipelines partagent la même case.
void memo() {
    PipelineMemo<int> kept;
    int asked = 0;
    const auto look = [&](const void* p) {
        ++asked;
        return static_cast<int>(reinterpret_cast<uintptr_t>(p)) * 10;
    };
    const auto at = [](uintptr_t value) { return reinterpret_cast<const void*>(value); };
    CHECK(kept.get(at(3), 1, look) == 30 && asked == 1);
    CHECK(kept.get(at(3), 1, look) == 30 && asked == 1);
    CHECK(kept.get(at(3), 2, look) == 30 && asked == 2);
    for (int round = 0; round < 2; ++round) {
        for (uintptr_t i = 1; i < 2000; ++i) CHECK(kept.get(at(i), 2, look) == static_cast<int>(i) * 10);
    }
}

}  // namespace

int main() {
    diag::open_log();
    memo();

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    const auto color = square(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const auto depth = square(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);

    // Le bloc du jeu, toujours à la même adresse d'une image à l'autre : c'est le cas difficile pour les réponses gardées.
    float block[shadow_schedule::kFloats] = {10, 20, 40, 80};
    for (int m = 3; m < 23; m += 4) {
        for (int i = 0; i < 4; ++i) block[m * 4 + i * 5] = 1;
    }
    constexpr D3D12_GPU_VIRTUAL_ADDRESS kBlock = 0x50000000;
    capture::constants::track(kBlock, sizeof(block), block);

    const auto viewport = [&](unsigned cascade) {
        const float half = kSide / 2.0f;
        shadow_cache::on_viewport(list.Get(), {(cascade & 1) * half, (cascade >> 1) * half, half, half, 0, 1});
    };
    struct Frame {
        unsigned skipped = 0;  // cascades sautées, un bit chacune
        D3D12_GPU_VIRTUAL_ADDRESS bound = 0;
    };
    bool reset = true;
    const auto frame = [&](bool clear) {
        Frame out;
        if (reset) shadow_cache::on_list_reset(list.Get());
        shadow_cache::on_targets(list.Get(), color.Get(), depth.Get());
        D3D12_RECT rects[3];
        if (clear) {
            shadow_cache::clear_rects(color.Get(), 0, rects);
            shadow_cache::clear_rects(depth.Get(), 0, rects);
        }
        for (unsigned cascade = 0; cascade < 4; ++cascade) {
            viewport(cascade);
            const bool first = shadow_cache::skip_draw(list.Get());
            for (int i = 0; i < 5; ++i) CHECK(shadow_cache::skip_draw(list.Get()) == first);  // toute la cascade pareil
            if (first) out.skipped |= 1u << cascade;
        }
        shadow_cache::on_targets(list.Get(), nullptr, nullptr);
        CHECK(!shadow_cache::skip_draw(list.Get()));
        out.bound = shadow_cache::on_cbv(list.Get(), 10, kBlock);
        for (const UINT root : {10u, 24u, 10u}) CHECK(shadow_cache::on_cbv(list.Get(), root, kBlock) == out.bound);
        CHECK(shadow_cache::on_cbv(list.Get(), 11, kBlock) == kBlock);  // un autre emplacement
        shadow_cache::on_present(true);
        return out;
    };

    shadow_cache::on_present(true);
    CHECK(shadow_cache::enabled());
    Frame frames[8];
    for (int i = 0; i < 4; ++i) frames[0] = frame(true);  // le temps de connaître la texture et les matrices
    for (int i = 0; i < 8; ++i) {
        reset = i < 4;  // ce qui est retenu par command list ne vaut que pour l'image, remise à zéro ou non
        frames[i] = frame(true);
    }
    reset = true;
    for (int i = 0; i < 8; ++i) {
        // À tour de rôle : une cascade sautée par image, l'autre à la suivante, et à chaque fois notre propre copie du bloc.
        CHECK(frames[i].skipped == (1u << 2) || frames[i].skipped == (1u << 3));
        CHECK(frames[i].bound != kBlock);
        if (i) CHECK(frames[i].skipped != frames[i - 1].skipped && frames[i].bound != frames[i - 1].bound);
    }
    CHECK(shadow_cache::take().failed == 0);

    // Un autre fil a ses propres réponses, mais reçoit la même adresse dans la même image.
    D3D12_GPU_VIRTUAL_ADDRESS here = shadow_cache::on_cbv(list.Get(), 10, kBlock), there = 0;
    std::thread([&] { there = shadow_cache::on_cbv(list.Get(), 10, kBlock); }).join();
    CHECK(here == there);
    shadow_cache::on_present(true);
    for (int i = 0; i < 4; ++i) frame(true);

    // Sans effacement épargné, l'ombre gardée n'existe plus : tout est dessiné, le bloc du jeu est laissé.
    const Frame uncleared = frame(false);
    CHECK(uncleared.skipped == 0 && uncleared.bound == kBlock);

    // Image où tout est dessiné, sur une command list jamais remise à zéro : les deux cascades comptent comme dessinées, et
    // la suivante peut sauter l'une comme l'autre.
    reset = false;
    for (int i = 0; i < 4; ++i) {
        frame(false);
        CHECK(frame(true).skipped != 0);
        if (i == 1) frame(true);  // pour l'autre tour
    }
    reset = true;

    // La caméra part d'un coup : les deux images suivantes au plus redessinent tout.
    frame(true);
    block[shadow_schedule::matrix(2) + 3] = block[shadow_schedule::matrix(3) + 3] = 0.5f;
    frame(true);
    const Frame moved = frame(true);
    CHECK(moved.skipped == 0 && moved.bound == kBlock);

    // Coupé : plus rien n'est sauté, y compris avec les réponses gardées.
    for (int i = 0; i < 4; ++i) frame(true);
    shadow_cache::on_present(false);
    shadow_cache::on_targets(list.Get(), color.Get(), depth.Get());
    viewport(2);
    CHECK(!shadow_cache::skip_draw(list.Get()) && shadow_cache::on_cbv(list.Get(), 10, kBlock) == kBlock);
    std::puts("OK");
    return 0;
}
