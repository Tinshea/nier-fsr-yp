// Le tri des ombres sur de vrais dessins de la carte graphique logicielle (WARP) : même calcul de position que le
// décor du jeu, un objet dans le carré et le même hors du carré. La vérification intégrée (pixels comptés par la carte)
// doit confirmer le tri, et dénoncer une boîte devenue fausse.
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "capture/constants.h"
#include "diag/log.h"
#include "fsr/list_state.h"
#include "fsr/shadow_trim.h"

#define CHECK(condition)                                                    \
    if (!(condition)) {                                                     \
        std::printf("ligne %d : %s\n", __LINE__, #condition);               \
        return 1;                                                           \
    }

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kIndices = 3000;
constexpr UINT64 kSize = 65536;
constexpr uint64_t kShader = 0x86c1ddecf74acb7e, kViewShader = 0xc05732486f769013;

const char kSource[] =
    "cbuffer W : register(b11) { row_major float4x4 world; };"
    "cbuffer L : register(b5) { row_major float4x4 light; };"
    "float4 vs(float3 p : POSITION) : SV_Position { return mul(light, mul(world, float4(p, 1))); }"
    "cbuffer C : register(b0) { row_major float4x4 view, projection; };"
    "float4 seen(float3 p : POSITION) : SV_Position { return mul(projection, mul(view, mul(world, float4(p, 1)))); }"
    "float ps(float4 p : SV_Position) : SV_Target { return p.z; }";

ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> queue;
ComPtr<ID3D12CommandAllocator> allocator;
ComPtr<ID3D12GraphicsCommandList> list;
ComPtr<ID3D12Fence> fence;
UINT64 fence_value = 0;

ComPtr<ID3D12Resource> make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    ComPtr<ID3D12Resource> out;
    device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&out));
    return out;
}

ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kSize;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return make(type, desc,
                type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON);
}

ComPtr<ID3D12Resource> square(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = 2048;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return make(D3D12_HEAP_TYPE_DEFAULT, desc, state);
}

bool open() { return SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(), nullptr)); }

bool finish() {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), ++fence_value);
    return SUCCEEDED(fence->SetEventOnCompletion(fence_value, nullptr));  // attend
}

}  // namespace

// « memory » : la place des modèles allégés n'en contient qu'un, pour deux objets vus tour à tour.
// « unseen » : s'arrête après la réécriture, non vue, d'un objet qui a un modèle allégé.
int main(int argc, char** argv) {
    const bool unseen = argc > 1 && std::string(argv[1]) == "unseen";
    const bool memory = argc > 1 && std::string(argv[1]) == "memory";
    const bool hardware = argc > 1 && std::string(argv[argc - 1]) == "hardware";  // à la main : la vraie carte
    diag::open_log();
    const std::wstring folder = diag::directory() + L"nier_fsr_bench\\";
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(hardware ? nullptr : warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    shadow_trim::on_device(device.Get(), false);
    CHECK(!shadow_trim::ready());  // réglage coupé : rien
    shadow_trim::on_device(device.Get(), true);
    CHECK(shadow_trim::ready());
    CreateDirectoryW(folder.c_str(), nullptr);
    DeleteFileW((folder + L"shadowtrim.txt").c_str());

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    // Signature : douze blocs de constantes, le numéro du bloc est celui du paramètre, comme dans le jeu.
    D3D12_ROOT_PARAMETER parameters[12]{};
    for (UINT i = 0; i < 12; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = i;
    }
    const D3D12_ROOT_SIGNATURE_DESC signature_desc{12, parameters, 0, nullptr,
                                                   D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob, vs, ps, seen;
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs,
                               nullptr)));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps,
                               nullptr)));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "seen", "vs_5_0", 0, 0, &seen,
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
    desc.InputLayout = {&element, 1};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
    desc.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pipeline, other, camera;
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline))));
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&other))));
    shadow_trim::on_pipeline(pipeline.Get(), desc, kShader, 0);
    shadow_trim::on_pipeline(other.Get(), desc, 0x1234, 0);
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.VS = {seen->GetBufferPointer(), seen->GetBufferSize()};
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&camera))));
    shadow_trim::on_pipeline(camera.Get(), desc, kViewShader, 0);

    const auto color = square(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                              D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto depth = square(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                              D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD), mesh = buffer(D3D12_HEAP_TYPE_DEFAULT),
               constants = buffer(D3D12_HEAP_TYPE_UPLOAD);
    CHECK(color && depth && upload && mesh && constants);
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    ComPtr<ID3D12DescriptorHeap> views;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&views))));
    const D3D12_CPU_DESCRIPTOR_HANDLE target = views->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, target);

    unsigned char* bytes = nullptr;
    CHECK(SUCCEEDED(upload->Map(0, nullptr, reinterpret_cast<void**>(&bytes))));
    // Un carré de demi-côté `half`, répété. Le premier sommet, très loin, n'est désigné par aucun indice.
    const auto fill = [&](float half, bool told, bool turned = false) {
        const float points[] = {900, 900, 900, -half, -half, 0.5f, half, -half, 0.5f, -half, half, 0.5f, half, half, 0.5f};
        const UINT16 quad[6] = {1, 2, 3, 3, 2, 4};
        UINT16 indices[kIndices];
        for (UINT i = 0; i < kIndices; ++i) indices[i] = quad[(i + (turned ? 3 : 0)) % 6];  // même boîte
        std::memcpy(bytes, points, sizeof(points));
        std::memcpy(bytes + 1024, indices, sizeof(indices));
        if (!open()) return false;
        if (told) shadow_trim::on_copy(mesh.Get(), 0, kSize);
        list->CopyBufferRegion(mesh.Get(), 0, upload.Get(), 0, kSize);
        return finish();
    };
    CHECK(fill(0.5f, true));

    float* values = nullptr;
    CHECK(SUCCEEDED(constants->Map(0, nullptr, reinterpret_cast<void**>(&values))));
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 3; ++i) std::memcpy(values + i * 64, identity, sizeof(identity));
    values[64 + 3] = 3;  // second objet : 3 sur x, hors du carré
    // La caméra : recule de 2,5, puis perspective (le bord de l'image est à 2 du centre, à la profondeur des objets).
    float* const eye = values + 256;
    std::memcpy(eye, identity, sizeof(identity));
    eye[11] = -2.5f;
    const float projection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0.1f, 0, 0, -1, 0};
    std::memcpy(eye + 16, projection, sizeof(projection));
    for (const auto& b : {upload, mesh, constants}) {
        capture::constants::on_buffer(b.Get(), b->GetDesc());
        shadow_trim::on_buffer(b.Get(), b->GetDesc());
    }

    ID3D12Resource* source = mesh.Get();
    ID3D12PipelineState* used = pipeline.Get();
    float corner = 0;  // quart en haut à gauche, la cascade la plus proche
    float side = 1024;
    bool skipped[2] = {};
    // Une image du jeu, interceptions comprises.
    bool wanted = true;  // le réglage du menu
    const shadow_trim::Measured* measured = nullptr;
    bool late = false;
    bool lean_setting = false;  // le réglage des modèles allégés
    shadow_trim::Swap swaps[2];  // modèles allégés de la dernière image
    bool second_plain = false;   // le second dessin ne les accepte pas
    D3D12_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    const auto frame = [&] {
        if (!open()) return false;
        const void* l = list.Get();
        const D3D12_VERTEX_BUFFER_VIEW vertices{source->GetGPUVirtualAddress(), 60, 12};
        const D3D12_INDEX_BUFFER_VIEW indices{source->GetGPUVirtualAddress() + 1024, kIndices * 2, DXGI_FORMAT_R16_UINT};
        const D3D12_VIEWPORT viewport{corner, corner, side, side, 0, 1};
        const D3D12_RECT scissor{0, 0, 2048, 2048};
        const D3D12_GPU_VIRTUAL_ADDRESS c = constants->GetGPUVirtualAddress();
        shadow_trim::on_list_reset(l);
        list_state::on_reset(l, nullptr);
        shadow_trim::on_targets(l, color.Get(), depth.Get());
        shadow_trim::on_viewport(l, viewport);
        shadow_trim::on_vertex_buffers(l, 0, 1, &vertices);
        shadow_trim::on_index_buffer(l, &indices);
        shadow_trim::on_topology(l, topology);
        list_state::on_cbv(l, list_state::kGraphics, 5, c + 512);
        list_state::on_cbv(l, list_state::kGraphics, 0, c + 1024);
        list->SetPipelineState(used);
        list->SetGraphicsRootSignature(signature.Get());
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        const float background[4] = {9, 9, 9, 9};
        list->ClearRenderTargetView(target, background, 0, nullptr);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->IASetVertexBuffers(0, 1, &vertices);
        list->IASetIndexBuffer(&indices);
        list->SetGraphicsRootConstantBufferView(5, c + 512);
        list->SetGraphicsRootConstantBufferView(0, c + 1024);
        for (int i = 0; i < 2; ++i) {
            list_state::on_cbv(l, list_state::kGraphics, 11, c + i * 256);
            list->SetGraphicsRootConstantBufferView(11, c + i * 256);
            shadow_trim::Swap& swap = swaps[i] = {};
            skipped[i] = shadow_trim::skip_draw(list.Get(), used, kIndices, 1, 0, 0,
                                                i == 1 && second_plain ? nullptr : &swap);
            if (!skipped[i]) {
                if (swap.count) {  // comme capture/frame_graph
                    list->IASetVertexBuffers(swap.slot, 1, &swap.vertices);
                    list->IASetIndexBuffer(&swap.indices);
                    list->DrawIndexedInstanced(swap.count, 1, 0, 0, 0);
                    list->IASetVertexBuffers(swap.slot, 1, &swap.game_vertices);
                    list->IASetIndexBuffer(&swap.game_indices);
                } else {
                    list->DrawIndexedInstanced(kIndices, 1, 0, 0, 0);
                }
                shadow_trim::after_draw(list.Get());
            }
        }
        // Le jeu réécrit sa caméra entre l'enregistrement et l'envoi : la carte voit la dernière.
        if (late) eye[3] = -3;
        const bool sent = finish();
        if (sent) shadow_trim::on_present(queue.Get(), wanted, measured, lean_setting);
        if (late) eye[3] = 0;
        return sent;
    };
    // Images jusqu'à ce que l'objet soit mesuré.
    const auto settle = [&] {
        for (int i = 0; i < 300; ++i) {
            if (!frame()) return false;
            const shadow_trim::Counts counts = shadow_trim::take();
            if (counts.known + counts.refused == 1 && counts.waiting == 0) return frame();
            Sleep(1);
        }
        return false;
    };
    // Demande, puis assez d'images pour qu'elle soit lue.
    const auto ask = [&](const char* word) {
        {
            std::ofstream request(folder + L"shadowtrim.txt");
            request << word;
        }
        for (int i = 0; i < 4000; ++i) {
            if (!frame()) return false;
            if (GetFileAttributesW((folder + L"shadowtrim.txt").c_str()) == INVALID_FILE_ATTRIBUTES) return frame();
            Sleep(1);
        }
        return false;
    };
    const auto check = [&] {
        {
            std::ofstream request(folder + L"shadowtrim.txt");
            request << "check";
        }
        for (int i = 0; i < 4000; ++i) {
            if (!frame()) return false;
            if (shadow_trim::last_check().frames) return true;
            Sleep(1);
        }
        return false;
    };

    CHECK(frame() && !skipped[0] && !skipped[1]);  // boîte inconnue : tout est dessiné
    CHECK(settle() && !skipped[0] && skipped[1]);
    wanted = false;  // coupé en cours de partie, puis remis : suivi dès l'image suivante
    CHECK(frame() && frame() && !skipped[0] && !skipped[1]);
    wanted = true;
    CHECK(frame() && frame() && !skipped[0] && skipped[1]);

    used = other.Get();  // shader inconnu
    CHECK(frame() && !skipped[0] && !skipped[1]);
    // Ce que chaque fil a retenu d'un pipeline suit les changements : la même adresse resservie à un shader connu, puis non.
    shadow_trim::on_pipeline(other.Get(), desc, kShader, 0);
    CHECK(frame() && !skipped[0] && skipped[1]);
    shadow_trim::on_pipeline(other.Get(), desc, 0x1234, 0);
    CHECK(frame() && !skipped[0] && !skipped[1]);
    used = pipeline.Get();
    side = 2048;  // pas un quart de la texture
    CHECK(frame() && !skipped[0] && !skipped[1]);
    side = corner = 1024;  // la cascade la plus lointaine : pas testée
    CHECK(frame() && !skipped[0] && !skipped[1]);
    corner = 0;
    values[128 + 3] = -3;  // la cascade suit le second objet : les rôles s'échangent
    CHECK(frame() && skipped[0] && !skipped[1]);
    values[128 + 3] = 0;

    CHECK(check());
    shadow_trim::Check result = shadow_trim::last_check();
    std::printf("juste : %u hors du carré, %u visibles ; %u gardés, %u visibles\n", result.outside, result.wrong,
                result.inside, result.shown);
    CHECK(result.outside >= 90 && result.wrong == 0 && result.inside == result.outside && result.shown == result.inside);
    CHECK(shadow_trim::last_check(true).outside == 0 && shadow_trim::last_check(true).inside == 0);

    // Tri de l'image : coupé tant qu'on ne le demande pas, sans rapport avec les cascades, et coupé par le réglage.
    used = camera.Get();
    side = 256;
    CHECK(frame() && !skipped[0] && !skipped[1]);
    CHECK(ask("view") && frame() && !skipped[0] && skipped[1]);
    wanted = false;
    CHECK(frame() && frame() && !skipped[0] && !skipped[1]);
    wanted = true;
    CHECK(frame() && frame() && skipped[1]);
    eye[3] = -3;  // la caméra va vers la droite : les rôles s'échangent
    CHECK(frame() && skipped[0] && !skipped[1]);
    eye[3] = 0, eye[11] = 2.5f;  // elle leur tourne le dos
    CHECK(frame() && skipped[0] && skipped[1]);
    eye[11] = -2.5f;
    shadow_trim::Measured order;  // une mesure passe avant la demande
    measured = &order;
    CHECK(frame() && frame() && !skipped[0] && !skipped[1]);
    order.view = order.learn_view = true;
    CHECK(frame() && frame() && !skipped[0] && skipped[1]);
    used = pipeline.Get();  // et ne touche pas aux ombres
    side = 1024;
    CHECK(frame() && !skipped[0] && !skipped[1]);
    measured = nullptr;
    CHECK(frame() && frame() && skipped[1]);
    used = camera.Get();
    side = 256;
    CHECK(ask("check"));
    shadow_trim::Check image;
    for (int i = 0; i < 4000 && image.outside == 0; ++i) {
        CHECK(frame());
        image = shadow_trim::last_check(true);
        Sleep(1);
    }
    std::printf("image : %u hors du champ, %u visibles ; %u gardés, %u visibles\n", image.outside, image.wrong,
                image.inside, image.shown);
    CHECK(image.outside >= 90 && image.wrong == 0 && image.inside == image.outside && image.shown == image.inside);
    CHECK(image.late == 0);
    late = true;
    CHECK(ask("check"));
    for (int i = 0; i < 4000 && image.wrong == 0; ++i) {
        CHECK(frame());
        image = shadow_trim::last_check(true);
        Sleep(1);
    }
    CHECK(image.wrong >= 90 && image.wrong == image.outside && image.late == image.wrong);
    late = false;
    CHECK(ask("noview") && frame() && !skipped[0] && !skipped[1]);
    used = pipeline.Get();
    side = 1024;
    CHECK(frame() && frame() && skipped[1]);

    // Modèles allégés : la même image, au bit près, et les tampons du jeu remis après chaque dessin.
    const auto picture = [&](std::vector<UINT>& out) {
        static const ComPtr<ID3D12Resource> back = [] {
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            d.Width = 2048ull * 2048 * 4;
            d.Height = d.DepthOrArraySize = d.MipLevels = 1;
            d.SampleDesc.Count = 1;
            d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            return make(D3D12_HEAP_TYPE_READBACK, d, D3D12_RESOURCE_STATE_COPY_DEST);
        }();
        if (!back || !open()) return false;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {color.Get(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
        list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to{back.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, 2048, 2048, 1, 2048 * 4};
        const D3D12_TEXTURE_COPY_LOCATION from{color.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        void* data = nullptr;
        if (!finish() || FAILED(back->Map(0, nullptr, &data))) return false;
        const UINT* pixels = static_cast<const UINT*>(data);
        out.assign(pixels, pixels + 2048 * 2048);
        back->Unmap(0, nullptr);
        return true;
    };
    const auto lean_ready = [&] {
        for (int i = 0; i < 4000; ++i) {
            if (!frame()) return false;
            if (swaps[0].count) return true;
            Sleep(1);
        }
        return false;
    };
    values[64 + 3] = 0.7f;  // le second dépasse du carré : les deux se dessinent
    std::vector<UINT> plain, lean;
    CHECK(frame() && !skipped[0] && !skipped[1] && swaps[0].count == 0 && picture(plain));
    CHECK(std::count_if(plain.begin(), plain.end(), [&](UINT v) { return v != plain.back(); }) > 10000);
    if (memory) {
        shadow_trim::limit_lean_memory(8192, 1);
        const auto second = buffer(D3D12_HEAP_TYPE_DEFAULT);
        CHECK(second && open());
        list->CopyBufferRegion(second.Get(), 0, upload.Get(), 0, kSize);
        CHECK(finish());
        shadow_trim::on_buffer(second.Get(), second->GetDesc());
        lean_setting = true;
        CHECK(lean_ready());  // par le réglage ; le fichier de commande passe outre
        CHECK(ask("nolean") && frame() && !swaps[0].count);
        lean_setting = false;
        CHECK(ask("lean") && lean_ready());
        bool starved = false;
        unsigned evicted = 0;
        for (ID3D12Resource* const next : {second.Get(), mesh.Get(), second.Get()}) {
            source = next;
            // Dessiné comme d'habitude tant qu'il attend, puis allégé : la même image dans les deux cas.
            CHECK(frame() && !swaps[0].count && picture(lean) && plain == lean);
            int waited = 0;
            for (; waited < 3000 && !swaps[0].count; ++waited) {
                CHECK(frame());
                const shadow_trim::Counts counts = shadow_trim::take();
                starved = starved || counts.lean_starved;
                evicted += counts.lean_evicted;
                CHECK(!counts.lean_refused && !counts.broken && counts.lean_bytes <= 8192);
            }
            std::printf("place reprise en %d images\n", waited);
            CHECK(waited >= 300 && waited < 3000 && picture(lean) && plain == lean);
        }
        CHECK(starved && evicted == 3);
        std::printf("ok\n");
        return 0;
    }
    CHECK(ask("lean") && lean_ready());
    CHECK(swaps[0].count == kIndices && swaps[1].count == kIndices && swaps[0].vertices.SizeInBytes == 4 * 12 &&
          swaps[0].indices.Format == DXGI_FORMAT_R16_UINT);
    CHECK(picture(lean) && plain == lean);
    second_plain = true;  // le second reprend les tampons du jeu
    CHECK(frame() && swaps[0].count && !swaps[1].count && picture(lean) && plain == lean);
    second_plain = false;
    corner = 1024;  // la cascade la plus lointaine, jamais triée, a aussi ses modèles allégés
    CHECK(frame() && swaps[0].count && swaps[1].count);
    corner = 0;
    topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;  // des bandes : jamais
    CHECK(frame() && !swaps[0].count);
    topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    used = camera.Get();  // ce shader lit autre chose que la position
    CHECK(frame() && !swaps[0].count);
    used = pipeline.Get();
    CHECK(fill(0.25f, true));  // réécrit par le jeu : le modèle du jeu, tout de suite, puis le nouveau allégé
    CHECK(frame() && !swaps[0].count && picture(plain) && lean_ready() && picture(lean) && plain == lean);
    CHECK(fill(0.5f, true) && lean_ready());
    const shadow_trim::Counts stock = shadow_trim::take();
    CHECK(stock.rechecked == 1);  // relu une seule fois : pour son premier modèle allégé
    CHECK(stock.lean_ready == 1 && stock.lean_refused == 0 && stock.lean_draws > 0);
    values[64 + 3] = 3;
    CHECK(frame() && skipped[1] && swaps[0].count);  // le tri d'abord, l'allègement de ce qui reste
    const auto rechecked = [&](bool& broken) {  // attend que l'objet soit relu
        broken = false;
        for (int i = 0; i < 6000; ++i) {
            if (!frame()) return false;
            const shadow_trim::Counts counts = shadow_trim::take();
            broken = counts.broken;
            if (counts.rechecked || broken) return true;
        }
        return false;
    };
    bool cut = false;
    if (unseen) {  // boîte égale, contenu différent : notre copie est périmée, tout se coupe
        CHECK(fill(0.5f, false, true) && rechecked(cut));
        CHECK(cut);
        CHECK(frame() && !skipped[1] && !swaps[0].count);
        std::printf("ok\n");
        return 0;
    }
    CHECK(ask("nolean") && frame() && !swaps[0].count);
    // Sans modèle allégé, seule la boîte compte : le même changement ne coupe pas le tri.
    CHECK(fill(0.5f, true));
    for (int i = 0; i < 4000 && !skipped[1]; ++i) CHECK(frame());
    CHECK(skipped[1]);
    shadow_trim::take();
    CHECK(fill(0.5f, false, true) && rechecked(cut) && !cut && frame() && skipped[1]);
    for (int i = 0; i < 100; ++i) CHECK(frame());  // les places oubliées sont rendues
    CHECK(shadow_trim::take().lean_bytes <= 2 * 6144);

    // L'objet grandit et le jeu l'écrit : oublié aussitôt, puis remesuré ; il touche maintenant le carré.
    CHECK(fill(4, true));
    CHECK(frame() && !skipped[0] && !skipped[1]);
    CHECK(settle() && !skipped[0] && !skipped[1]);
    CHECK(fill(0.5f, true));
    CHECK(settle() && skipped[1]);

    // Le même changement, mais passé inaperçu : la vérification le voit, puis la remesure coupe le tri.
    CHECK(fill(4, false));
    CHECK(frame() && skipped[1]);
    const unsigned before = result.frames;
    {
        std::ofstream request(folder + L"shadowtrim.txt");
        request << "check";
    }
    for (int i = 0; i < 4000 && result.wrong == 0; ++i) {
        CHECK(frame());
        result = shadow_trim::last_check();
        Sleep(1);
    }
    CHECK(result.frames == before && result.outside >= 90 && result.wrong == result.outside);
    bool broken = false;
    for (int i = 0; i < 4000 && !broken; ++i) {
        CHECK(frame());
        broken = shadow_trim::take().broken;
    }
    CHECK(broken && frame() && !skipped[0] && !skipped[1]);
    std::printf("ok\n");
    return 0;
}
