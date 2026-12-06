// Le vrai flou du jeu (c33cefcf), original puis retouché, rendu sur les mêmes textures et constantes :
// à l'échelle 1 le résultat doit être identique au bit près ; à l'échelle 0,5 il doit changer.
// Usage : shader_patch_gpu_test <c33cefcf549abb2e.cso>   (sans argument : le test est ignoré)
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "capture/shader_patch.h"

using Microsoft::WRL::ComPtr;
namespace patch = capture::shader_patch;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)
#define OK(call) CHECK(SUCCEEDED(call))

namespace {

constexpr UINT kSize = 64;

D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE type) { return {type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1}; }

D3D12_RESOURCE_DESC buffer_desc(UINT64 size) {
    return {D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
            D3D12_RESOURCE_FLAG_NONE};
}

D3D12_RESOURCE_DESC texture_desc(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    return {D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, kSize, kSize, 1, 1, format, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, flags};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("ignoré : chemin du shader du jeu non donné\n");
        return 0;
    }
    std::ifstream file(argv[1], std::ios::binary);
    const std::string game((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(patch::fingerprint(game.data(), game.size()) == 0xc33cefcf549abb2eull);

    ComPtr<ID3D12Device> device;
    OK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));

    // Racine : 4 constantes (b0, b1, b12, b13), une table de 2 textures, 2 échantillonneurs.
    const UINT registers[4] = {0, 1, 12, 13};
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameters[5]{};
    for (int i = 0; i < 4; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = registers[i];
    }
    parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[4].DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    for (UINT i = 0; i < 2; ++i) {
        samplers[i].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].ShaderRegister = i;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    const D3D12_ROOT_SIGNATURE_DESC root{5, parameters, 2, samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    OK(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
    ComPtr<ID3D12RootSignature> signature;
    OK(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature)));

    constexpr char kVertex[] = "float4 main(uint i : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position {"
                               " uv = float2((i << 1) & 2, i & 2); return float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1); }";
    ComPtr<ID3DBlob> vertex, errors;
    OK(D3DCompile(kVertex, sizeof(kVertex) - 1, nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vertex, &errors));

    auto make_pipeline = [&](const void* code, size_t size, ComPtr<ID3D12PipelineState>& out) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
        state.pRootSignature = signature.Get();
        state.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
        state.PS = {code, size};
        state.RasterizerState = {D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, 0,
                                 D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF};
        state.SampleMask = 0xFFFFFFFF;
        state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        state.NumRenderTargets = 1;
        state.RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
        state.SampleDesc.Count = 1;
        state.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        return SUCCEEDED(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&out)));
    };
    ComPtr<ID3D12PipelineState> original, same, half;
    std::vector<uint8_t> patched_one, patched_half;
    CHECK(patch::scale_input_uv(game.data(), game.size(), 1.0f, {3}, patched_one));
    CHECK(patch::scale_input_uv(game.data(), game.size(), 0.5f, {3}, patched_half));
    CHECK(make_pipeline(game.data(), game.size(), original));
    CHECK(make_pipeline(patched_one.data(), patched_one.size(), same));
    CHECK(make_pipeline(patched_half.data(), patched_half.size(), half));

    // Constantes plausibles. cb0[7] est la dernière ligne de g_Proj ; cb12 = taille de la zone ; cb13 = conversion de
    // la profondeur ; cb1 = rayon et limites du flou.
    float scene[32] = {};
    scene[28] = 0; scene[29] = 0; scene[30] = -1.0f; scene[31] = 0;
    float screen[4] = {0.5f / kSize, 0.5f / kSize, static_cast<float>(kSize), static_cast<float>(kSize)};
    float camera[8] = {0.04f, 0.9f, 1.2f, 0.7f, 0, 0, 0, 0};
    float params[8] = {2.0f, 0, 0, 0, 3.0f, 0.5f, 4.0f, 0};
    const float* constants[4] = {scene, params, screen, camera};
    const UINT sizes[4] = {sizeof(scene), sizeof(params), sizeof(screen), sizeof(camera)};
    ComPtr<ID3D12Resource> constant_buffers[4];
    for (int i = 0; i < 4; ++i) {
        const auto h = heap(D3D12_HEAP_TYPE_UPLOAD);
        const auto d = buffer_desc(256);
        OK(device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                           IID_PPV_ARGS(&constant_buffers[i])));
        void* mapped = nullptr;
        OK(constant_buffers[i]->Map(0, nullptr, &mapped));
        std::memcpy(mapped, constants[i], sizes[i]);
        constant_buffers[i]->Unmap(0, nullptr);
    }

    // Textures : couleur (motif non nul) et « profondeur » (dégradé), toutes deux lues en flottants.
    auto upload_texture = [&](DXGI_FORMAT format, UINT texel, auto&& fill, ComPtr<ID3D12Resource>& texture,
                              ComPtr<ID3D12Resource>& staging, UINT& pitch) {
        const auto h = heap(D3D12_HEAP_TYPE_DEFAULT);
        const auto d = texture_desc(format, D3D12_RESOURCE_FLAG_NONE);
        if (FAILED(device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&texture)))) {
            return false;
        }
        pitch = (kSize * texel + 255) & ~255u;
        const auto u = heap(D3D12_HEAP_TYPE_UPLOAD);
        const auto b = buffer_desc(static_cast<UINT64>(pitch) * kSize);
        if (FAILED(device->CreateCommittedResource(&u, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&staging)))) {
            return false;
        }
        uint8_t* mapped = nullptr;
        if (FAILED(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
            return false;
        }
        for (UINT y = 0; y < kSize; ++y) {
            for (UINT x = 0; x < kSize; ++x) {
                fill(mapped + y * pitch + x * texel, x, y);
            }
        }
        staging->Unmap(0, nullptr);
        return true;
    };
    ComPtr<ID3D12Resource> color, color_up, depth, depth_up;
    UINT color_pitch = 0, depth_pitch = 0;
    CHECK(upload_texture(DXGI_FORMAT_R32G32B32A32_FLOAT, 16,
                         [](uint8_t* at, UINT x, UINT y) {
                             const float v[4] = {0.2f + 0.8f * (x % 16) / 16.0f, 0.1f + 0.9f * (y % 8) / 8.0f,
                                                 0.3f + 0.7f * ((x + y) % 32) / 32.0f, 1.0f};
                             std::memcpy(at, v, 16);
                         },
                         color, color_up, color_pitch));
    CHECK(upload_texture(DXGI_FORMAT_R32_FLOAT, 4,
                         [](uint8_t* at, UINT x, UINT y) {
                             const float v = 0.2f + 0.6f * (x + 2 * y) / (3.0f * kSize);
                             std::memcpy(at, &v, 4);
                         },
                         depth, depth_up, depth_pitch));

    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    ComPtr<ID3D12DescriptorHeap> views;
    OK(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&views)));
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = views->GetCPUDescriptorHandleForHeapStart();
    device->CreateShaderResourceView(color.Get(), nullptr, cpu);
    cpu.ptr += step;
    device->CreateShaderResourceView(depth.Get(), nullptr, cpu);

    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    OK(device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap)));
    ComPtr<ID3D12Resource> target;
    {
        const auto h = heap(D3D12_HEAP_TYPE_DEFAULT);
        const auto d = texture_desc(DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        OK(device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                           IID_PPV_ARGS(&target)));
    }
    device->CreateRenderTargetView(target.Get(), nullptr, rtv_heap->GetCPUDescriptorHandleForHeapStart());
    ComPtr<ID3D12Resource> readback;
    const UINT row = kSize * 16;  // multiple de 256
    {
        const auto h = heap(D3D12_HEAP_TYPE_READBACK);
        const auto d = buffer_desc(static_cast<UINT64>(row) * kSize);
        OK(device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                           IID_PPV_ARGS(&readback)));
    }

    ComPtr<ID3D12CommandQueue> queue;
    const D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    OK(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12CommandAllocator> allocator;
    OK(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;
    OK(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    ComPtr<ID3D12Fence> fence;
    OK(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 fence_value = 0;
    auto run = [&]() {
        OK(list->Close());
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        OK(queue->Signal(fence.Get(), ++fence_value));
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        OK(fence->SetEventOnCompletion(fence_value, event));
        WaitForSingleObject(event, 20000);
        CloseHandle(event);
        OK(allocator->Reset());
        OK(list->Reset(allocator.Get(), nullptr));
        return 0;
    };
    auto barrier = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &b);
    };
    auto copy_in = [&](ID3D12Resource* texture, ID3D12Resource* staging, DXGI_FORMAT format, UINT pitch) {
        D3D12_TEXTURE_COPY_LOCATION dst{texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        D3D12_TEXTURE_COPY_LOCATION src{staging, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        src.PlacedFootprint.Footprint = {format, kSize, kSize, 1, pitch};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        barrier(texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    };
    copy_in(color.Get(), color_up.Get(), DXGI_FORMAT_R32G32B32A32_FLOAT, color_pitch);
    copy_in(depth.Get(), depth_up.Get(), DXGI_FORMAT_R32_FLOAT, depth_pitch);

    auto render = [&](ID3D12PipelineState* pipeline, std::vector<float>& pixels) {
        const float clear[4] = {-7, -7, -7, -7};
        const auto rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        const D3D12_VIEWPORT viewport{0, 0, kSize, kSize, 0, 1};
        const D3D12_RECT scissor{0, 0, kSize, kSize};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->SetPipelineState(pipeline);
        list->SetGraphicsRootSignature(signature.Get());
        ID3D12DescriptorHeap* heaps[] = {views.Get()};
        list->SetDescriptorHeaps(1, heaps);
        for (UINT i = 0; i < 4; ++i) {
            list->SetGraphicsRootConstantBufferView(i, constant_buffers[i]->GetGPUVirtualAddress());
        }
        list->SetGraphicsRootDescriptorTable(4, views->GetGPUDescriptorHandleForHeapStart());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        barrier(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, kSize, kSize, 1, row};
        D3D12_TEXTURE_COPY_LOCATION src{target.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        barrier(target.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (run()) {
            return 1;
        }
        const D3D12_RANGE all{0, static_cast<SIZE_T>(row) * kSize};
        void* mapped = nullptr;
        OK(readback->Map(0, &all, &mapped));
        pixels.assign(static_cast<float*>(mapped), static_cast<float*>(mapped) + kSize * kSize * 4);
        readback->Unmap(0, nullptr);
        return 0;
    };

    std::vector<float> a, b, c;
    CHECK(render(original.Get(), a) == 0);
    CHECK(render(same.Get(), b) == 0);
    CHECK(render(half.Get(), c) == 0);
    size_t written = 0, differ_one = 0, differ_half = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        written += a[i] != -7.0f;
        differ_one += std::memcmp(&a[i], &b[i], 16) != 0;
        differ_half += std::memcmp(&a[i], &c[i], 16) != 0;
    }
    std::printf("pixels écrits par l'original : %zu / %u ; différents à l'échelle 1 : %zu ; à l'échelle 0,5 : %zu\n",
                written, kSize * kSize, differ_one, differ_half);
    CHECK(written > kSize * kSize / 2);  // le test voit un vrai rendu
    CHECK(differ_one == 0);              // échelle 1 : identique au bit près
    CHECK(differ_half > 0);              // échelle 0,5 : la retouche agit
    return 0;
}
