// Le saut des objets cachés sur de vrais dessins de la carte graphique logicielle (WARP) : pré-passe puis scène, comme le
// jeu. L'image doit rester la même au bit près et les objets cachés ne plus calculer aucun sommet dans la scène.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "capture/constants.h"
#include "diag/log.h"
#include "fsr/hidden_skip.h"
#include "fsr/list_state.h"

#define CHECK(condition)                                      \
    if (!(condition)) {                                       \
        std::printf("ligne %d : %s\n", __LINE__, #condition); \
        return 1;                                             \
    }

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kIndices = 3000, kSide = 256;
constexpr UINT kObjects = 6;

const char kSource[] =
    "cbuffer W : register(b11) { float4 at; float4 size; };"
    "float4 vs(float3 p : POSITION) : SV_Position { return float4(p.xy * size.xy + at.xy, at.z, 1); }"
    "float ps(float4 p : SV_Position) : SV_Target { return p.z; }";

ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> queue;
ComPtr<ID3D12CommandAllocator> allocator;
ComPtr<ID3D12GraphicsCommandList> list;
ComPtr<ID3D12Fence> fence;
UINT64 fence_value = 0;

ComPtr<ID3D12Resource> make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                            const D3D12_CLEAR_VALUE* clear = nullptr) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    ComPtr<ID3D12Resource> out;
    device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, clear, IID_PPV_ARGS(&out));
    return out;
}

ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, UINT64 size, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return make(type, desc, state);
}

ComPtr<ID3D12Resource> square(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = kSide;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return make(D3D12_HEAP_TYPE_DEFAULT, desc, state);
}

bool open() { return SUCCEEDED(list->Reset(allocator.Get(), nullptr)); }

bool finish() {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), ++fence_value);
    return SUCCEEDED(fence->SetEventOnCompletion(fence_value, nullptr));  // attend
}

}  // namespace

int main(int argc, char** argv) {
    const bool hardware = argc > 1 && std::string(argv[1]) == "hardware";  // à la main : la vraie carte
    diag::open_log();
    ComPtr<ID3D12Debug> debug;  // présent seulement si les « outils graphiques » de Windows sont installés
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(hardware ? nullptr : warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    hidden_skip::on_device(device.Get());

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    D3D12_ROOT_PARAMETER parameters[12]{};
    for (UINT i = 0; i < 12; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = i;
    }
    const D3D12_ROOT_SIGNATURE_DESC signature_desc{12, parameters, 0, nullptr,
                                                   D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob, vs, ps;
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs,
                               nullptr)));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps,
                               nullptr)));
    const D3D12_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                           D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = signature.Get();
    desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.DepthStencilState.DepthEnable = TRUE;
    desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    desc.InputLayout = {&element, 1};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
    desc.SampleDesc.Count = 1;
    // Pré-passe ; la même avec un pixel shader inconnu ; scène ; la même avec d'autres faces visibles.
    ComPtr<ID3D12PipelineState> pipelines[4];
    for (int i = 0; i < 4; ++i) {
        const bool first = i < 2;
        desc.DepthStencilState.DepthWriteMask = first ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = first ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_EQUAL;
        desc.RasterizerState.CullMode = i == 3 ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_NONE;
        CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipelines[i]))));
        hidden_skip::on_pipeline(pipelines[i].Get(), desc, i == 0 ? 0x9197666cbe537b48 : 0x1234);
    }

    const auto color = square(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                              D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto depth = square(DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                              D3D12_RESOURCE_STATE_DEPTH_WRITE);
    constexpr auto kRead = D3D12_RESOURCE_STATE_GENERIC_READ;
    constexpr auto kTo = D3D12_RESOURCE_STATE_COPY_DEST;
    const auto mesh = buffer(D3D12_HEAP_TYPE_UPLOAD, 65536, kRead);
    const auto constants = buffer(D3D12_HEAP_TYPE_UPLOAD, 65536, kRead);
    const auto counted = buffer(D3D12_HEAP_TYPE_READBACK, 65536, kTo);
    const auto back = buffer(D3D12_HEAP_TYPE_READBACK, kSide * kSide * 4, kTo);
    CHECK(color && depth && mesh && constants && counted && back);
    ComPtr<ID3D12DescriptorHeap> targets, depths;
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&targets))));
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&depths))));
    const auto target = targets->GetCPUDescriptorHandleForHeapStart();
    const auto depth_view = depths->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, target);
    device->CreateDepthStencilView(depth.Get(), nullptr, depth_view);
    ComPtr<ID3D12QueryHeap> work;
    const D3D12_QUERY_HEAP_DESC work_desc{D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 2 * kObjects, 0};
    CHECK(SUCCEEDED(device->CreateQueryHeap(&work_desc, IID_PPV_ARGS(&work))));

    unsigned char* bytes = nullptr;
    CHECK(SUCCEEDED(mesh->Map(0, nullptr, reinterpret_cast<void**>(&bytes))));
    const float points[] = {-1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0};
    const UINT16 quad[6] = {0, 1, 2, 2, 1, 3};
    std::memcpy(bytes, points, sizeof(points));
    for (UINT i = 0; i < kIndices; ++i) std::memcpy(bytes + 1024 + i * 2, &quad[i % 6], 2);
    float* values = nullptr;
    CHECK(SUCCEEDED(constants->Map(0, nullptr, reinterpret_cast<void**>(&values))));
    capture::constants::track(constants->GetGPUVirtualAddress(), 65536, values);
    // Un mur ; un objet devant ; un derrière ; un hors du champ ; un dessiné avant le mur, puis recouvert ; un à côté.
    struct Place {
        float at[4], size[4];
    };
    Place places[kObjects] = {{{-0.4f, 0, 0.5f, 0}, {0.5f, 0.9f, 0, 0}},   {{-0.4f, 0, 0.3f, 0}, {0.2f, 0.2f, 0, 0}},
                              {{-0.4f, 0.1f, 0.7f, 0}, {0.2f, 0.2f, 0, 0}}, {{3, 0, 0.4f, 0}, {0.5f, 0.5f, 0, 0}},
                              {{-0.4f, 0.5f, 0.8f, 0}, {0.1f, 0.1f, 0, 0}}, {{0.6f, 0, 0.6f, 0}, {0.2f, 0.9f, 0, 0}}};
    const auto place = [&] {
        for (UINT i = 0; i < kObjects; ++i) std::memcpy(values + 64 * i, &places[i], sizeof(Place));
    };
    place();
    const UINT order[kObjects] = {4, 0, 1, 2, 3, 5};

    const D3D12_VERTEX_BUFFER_VIEW vertices{mesh->GetGPUVirtualAddress(), sizeof(points), 12};
    const D3D12_INDEX_BUFFER_VIEW indices{mesh->GetGPUVirtualAddress() + 1024, kIndices * 2, DXGI_FORMAT_R16_UINT};
    const D3D12_VIEWPORT viewport{0, 0, kSide, kSide, 0, 1};
    const D3D12_RECT rect{0, 0, kSide, kSide};
    UINT64 drawn[2 * kObjects]{};  // sommets calculés : pré-passe, scène
    std::vector<UINT> picture;
    UINT scene_count = kIndices;     // taille des dessins de la scène et de la pré-passe
    int first_pipeline = 0, second_pipeline = 2;
    bool twice = false, apart = false, other_thread = false, theirs = false, clear_between = false;
    bool late = false;  // l'objet caché vient sur le mur entre l'enregistrement et l'envoi de la scène
    const auto start = [&] {
        if (!open()) return false;
        ID3D12GraphicsCommandList* l = list.Get();
        hidden_skip::on_list_reset(l);
        list_state::on_reset(l, nullptr);
        l->SetGraphicsRootSignature(signature.Get());
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        l->IASetVertexBuffers(0, 1, &vertices);
        l->IASetIndexBuffer(&indices);
        if (hidden_skip::active()) hidden_skip::on_index_buffer(l, &indices);
        l->RSSetViewports(1, &viewport);
        l->RSSetScissorRects(1, &rect);
        l->OMSetRenderTargets(1, &target, FALSE, &depth_view);
        return true;
    };
    const auto draw = [&](UINT object, int pipeline, UINT query) {
        ID3D12GraphicsCommandList* l = list.Get();
        l->SetPipelineState(pipelines[pipeline].Get());
        const D3D12_GPU_VIRTUAL_ADDRESS at = constants->GetGPUVirtualAddress() + 256 * object;
        l->SetGraphicsRootConstantBufferView(11, at);
        list_state::on_cbv(l, list_state::kGraphics, 11, at);
        if (hidden_skip::active()) hidden_skip::before_draw(l, pipelines[pipeline].Get(), scene_count, 1, 0, 0);
        if (query != ~0u) l->BeginQuery(work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, query);
        l->DrawIndexedInstanced(scene_count, 1, 0, 0, 0);
        if (query != ~0u) l->EndQuery(work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, query);
        hidden_skip::after_draw(l);
    };
    const auto frame = [&] {
        allocator->Reset();
        if (!start()) return false;
        ID3D12GraphicsCommandList* l = list.Get();
        const float background[4] = {9, 9, 9, 9};
        if (hidden_skip::active()) {
            hidden_skip::on_targets(l, hidden_skip::Pass::Prepass, depth.Get());
            hidden_skip::on_depth_clear(depth.Get());
        }
        l->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        for (UINT i = 0; i < kObjects; ++i) draw(order[i], first_pipeline, order[i]);
        if (twice) draw(2, first_pipeline, ~0u);
        if (apart && (!finish() || !start())) return false;  // la scène dans une autre liste, envoyée après
        if (clear_between && hidden_skip::active()) hidden_skip::on_depth_clear(depth.Get());
        l->ClearRenderTargetView(target, background, 0, nullptr);
        if (hidden_skip::active()) {
            hidden_skip::on_targets(l, hidden_skip::Pass::Scene, depth.Get());
            if (theirs) hidden_skip::on_predication(l, mesh.Get());
        }
        const auto scene = [&] {
            for (UINT i = 0; i < kObjects; ++i) draw(i, second_pipeline, kObjects + i);
        };
        if (other_thread) {
            std::thread([&] {
                hidden_skip::on_index_buffer(l, &indices);
                hidden_skip::on_targets(l, hidden_skip::Pass::Scene, depth.Get());
                scene();
            }).join();
        } else {
            scene();
        }
        l->ResolveQueryData(work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 2 * kObjects, counted.Get(), 0);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {color.Get(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
        l->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to{back.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, kSide, kSide, 1, kSide * 4};
        const D3D12_TEXTURE_COPY_LOCATION from{color.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        l->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        l->ResourceBarrier(1, &barrier);
        if (late) values[64 * 2 + 2] = 0.5f;
        const bool sent = finish();
        if (late) values[64 * 2 + 2] = 0.7f;
        if (!sent) return false;
        void* data = nullptr;
        if (FAILED(counted->Map(0, nullptr, &data))) return false;
        const auto* statistics = static_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(data);
        for (UINT i = 0; i < 2 * kObjects; ++i) drawn[i] = statistics[i].VSInvocations;
        counted->Unmap(0, nullptr);
        if (FAILED(back->Map(0, nullptr, &data))) return false;
        picture.assign(static_cast<const UINT*>(data), static_cast<const UINT*>(data) + kSide * kSide);
        back->Unmap(0, nullptr);
        return true;
    };
    const auto skipped = [&] {  // objets sans aucun sommet calculé dans la scène, un bit chacun
        unsigned out = 0;
        for (UINT i = 0; i < kObjects; ++i) out |= drawn[kObjects + i] == 0 ? 1u << i : 0;
        return out;
    };
    const bool on = true, off = false;

    CHECK(frame() && skipped() == 0);
    const std::vector<UINT> plain = picture;
    const std::vector<UINT> sorted = [&] {
        std::vector<UINT> v = plain;
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
        return v;
    }();
    CHECK(sorted.size() == 4);  // fond, mur, objet devant, objet à côté
    hidden_skip::on_present(&on);
    CHECK(hidden_skip::active());
    for (int i = 0; i < 12; ++i) {  // plus que de tampons de réponses
        apart = i % 2 == 1;
        CHECK(frame());
        // Caché et hors du champ : sautés. Recouvert après coup : la pré-passe l'avait vu, il reste dessiné.
        CHECK(skipped() == 0b001100 && picture == plain);
    }
    apart = false;
    const hidden_skip::Counts counts = hidden_skip::take();
    CHECK(counts.asked == 72 && counts.conditional == 72 && counts.unknown == 0 && counts.twins == 0);
    // L'objet caché passe devant : sauté à une image, dessiné à la suivante.
    places[2].at[2] = 0.2f;
    place();
    CHECK(frame() && skipped() == 0b001000 && picture != plain);
    const std::vector<UINT> moved = picture;
    hidden_skip::on_present(&off);
    CHECK(!hidden_skip::active() && frame() && skipped() == 0 && picture == moved);
    places[2].at[2] = 0.7f;
    place();
    hidden_skip::on_present(&on);
    CHECK(frame() && skipped() == 0b001100 && picture == plain);
    // Au moindre doute, dessiné.
    twice = true;
    CHECK(frame() && skipped() == 0b001000 && picture == plain);
    twice = false;
    first_pipeline = 1;
    CHECK(frame() && skipped() == 0 && picture == plain);
    first_pipeline = 0;
    second_pipeline = 3;
    CHECK(frame());
    second_pipeline = 2;
    CHECK(skipped() == 0);
    other_thread = true;
    CHECK(frame() && skipped() == 0 && picture == plain);
    other_thread = false;
    theirs = true;
    CHECK(frame() && skipped() == 0 && picture == plain);
    theirs = false;
    clear_between = true;
    CHECK(frame() && skipped() == 0 && picture == plain);
    clear_between = false;
    scene_count = kIndices - 6;
    CHECK(frame() && skipped() == 0 && picture == plain);
    scene_count = kIndices;
    CHECK(frame() && skipped() == 0b001100 && picture == plain);

    // Vérification : rien n'est sauté, la carte compte. Aucune erreur, puis une erreur faite exprès, qui doit se voir.
    hidden_skip::on_present(&off);
    const std::wstring folder = diag::directory() + L"nier_fsr_bench\\";
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto ask = [&](const char* word) {
        {
            std::ofstream request(folder + L"hiddenskip.txt");
            request << word;
        }
        for (int i = 0; i < 4000; ++i) {
            hidden_skip::on_present(nullptr, queue.Get());
            if (GetFileAttributesW((folder + L"hiddenskip.txt").c_str()) == INVALID_FILE_ATTRIBUTES) return true;
            Sleep(1);
        }
        return false;
    };
    CHECK(ask("check") && hidden_skip::active());
    hidden_skip::take();
    const auto checked = [&] {
        for (int i = 0; i < 20; ++i) {
            if (!frame()) return false;
            hidden_skip::on_present(nullptr, queue.Get());
        }
        for (int i = 0; i < 5; ++i) {
            Sleep(20);
            hidden_skip::on_present(nullptr, queue.Get());
        }
        return true;
    };
    CHECK(checked() && skipped() == 0 && picture == plain);
    hidden_skip::Counts seen = hidden_skip::take();
    std::printf("vérification : %llu relus, %llu à sauter, %llu visibles\n", static_cast<unsigned long long>(seen.checked),
                static_cast<unsigned long long>(seen.hidden), static_cast<unsigned long long>(seen.wrong));
    CHECK(seen.checked >= 60 && seen.checked % kObjects == 0 && seen.hidden * 3 == seen.checked && seen.wrong == 0);
    apart = late = true;  // la pré-passe part avant : elle l'a vu caché
    CHECK(checked());
    seen = hidden_skip::take();
    CHECK(seen.wrong >= 10 && seen.wrong * 2 == seen.hidden);
    apart = late = false;
    CHECK(ask("off") && !hidden_skip::active() && frame() && picture == plain);

    ComPtr<ID3D12InfoQueue> messages;
    if (SUCCEEDED(device.As(&messages))) {
        unsigned errors = 0;
        for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            messages->GetMessage(i, nullptr, &size);
            std::vector<char> data(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(data.data());
            messages->GetMessage(i, message, &size);
            if (message->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
            ++errors;
            std::printf("%s\n", message->pDescription);
        }
        CHECK(errors == 0);
        std::printf("vérificateur de Windows : aucune erreur\n");
    } else {
        std::printf("vérificateur de Windows absent\n");
    }
    std::printf("ok\n");
    return 0;
}
