// Le comptage des objets cachés sur de vrais dessins de la carte graphique logicielle (WARP). Scène connue : un objet
// lointain dessiné d'abord, un mur qui le cache, un objet derrière le mur, un hors champ, un à côté du mur.
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "capture/constants.h"
#include "capture/hidden_census.h"
#include "diag/log.h"
#include "fsr/list_state.h"

#define CHECK(condition)                                                    \
    if (!(condition)) {                                                     \
        std::printf("ligne %d : %s\n", __LINE__, #condition);               \
        return 1;                                                           \
    }

using Microsoft::WRL::ComPtr;
namespace census = capture::hidden_census;

namespace {

const char kSource[] =
    "cbuffer W : register(b11) { float4 place; };"  // centre x, y, profondeur, demi-côté
    "float4 vs(uint i : SV_VertexID) : SV_Position {"
    " uint k = i == 3 ? 2 : i == 4 ? 1 : i == 5 ? 3 : i;"
    " float2 c = float2(k & 1 ? 1 : -1, k & 2 ? 1 : -1);"
    " return float4(place.xy + c * place.w, place.z, 1); }"
    "float ps(float4 p : SV_Position) : SV_Target { return p.z; }";

ComPtr<ID3D12Device> device;

ComPtr<ID3D12Resource> make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    ComPtr<ID3D12Resource> out;
    device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&out));
    return out;
}

ComPtr<ID3D12Resource> texture(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = 64;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return make(D3D12_HEAP_TYPE_DEFAULT, desc, state);
}

struct Line {
    char pass = 0;
    std::string vertex, pixel, mesh, object;
    int compare = 0, writes = 0, blends = 0;
    unsigned count = 0, instances = 0;
    unsigned long long visible = 0, vertices = 0, primitives = 0, pixels = 0;
};

}  // namespace

int main() {
    const std::wstring folder = diag::directory() + L"nier_fsr_bench\\";
    const std::wstring result = folder + L"hidden_essai.txt";
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    census::on_device(device.Get());
    CHECK(!census::busy());
    CreateDirectoryW(folder.c_str(), nullptr);
    DeleteFileW(result.c_str());

    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    // Le numéro du bloc est celui du paramètre, comme dans le jeu.
    D3D12_ROOT_PARAMETER parameters[12]{};
    for (UINT i = 0; i < 12; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = i;
    }
    const D3D12_ROOT_SIGNATURE_DESC signature_desc{12, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob, vs, ps;
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs,
                               nullptr)));
    CHECK(SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps,
                               nullptr)));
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
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
    desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    desc.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> first, second;
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&first))));
    census::on_pipeline(first.Get(), desc, 0xA, 0xB);
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&second))));
    census::on_pipeline(second.Get(), desc, 0xC, 0xD);

    const auto color = texture(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                               D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto depth = texture(DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                               D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_RESOURCE_DESC bytes{};
    bytes.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bytes.Width = 65536;
    bytes.Height = bytes.DepthOrArraySize = bytes.MipLevels = 1;
    bytes.SampleDesc.Count = 1;
    bytes.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto constants = make(D3D12_HEAP_TYPE_UPLOAD, bytes, D3D12_RESOURCE_STATE_GENERIC_READ);
    CHECK(color && depth && constants);
    capture::constants::on_buffer(constants.Get(), constants->GetDesc());
    float* values = nullptr;
    CHECK(SUCCEEDED(constants->Map(0, nullptr, reinterpret_cast<void**>(&values))));
    const float places[5][4] = {{-0.5f, 0, 0.9f, 0.2f},   // lointain, dessiné avant le mur qui le couvre
                                {-0.5f, 0, 0.2f, 0.5f},   // le mur : moitié gauche, 32 x 32 pixels
                                {-0.5f, 0, 0.5f, 0.25f},  // derrière le mur
                                {3, 0, 0.5f, 0.25f},      // hors champ
                                {0.5f, 0, 0.5f, 0.25f}};  // à côté du mur : 16 x 16 pixels
    for (int i = 0; i < 5; ++i) std::memcpy(values + i * 64, places[i], sizeof(places[i]));

    ComPtr<ID3D12DescriptorHeap> targets, depths;
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets))));
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths))));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = targets->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = depths->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, rtv);
    device->CreateDepthStencilView(depth.Get(), nullptr, dsv);

    const auto pass = [&](census::Pass which, ID3D12PipelineState* pipeline) {
        census::on_targets(list.Get(), which);
        list->SetPipelineState(pipeline);
        for (int i = 0; i < 5; ++i) {
            const D3D12_GPU_VIRTUAL_ADDRESS at = constants->GetGPUVirtualAddress() + i * 256;
            list->SetGraphicsRootConstantBufferView(11, at);
            list_state::on_cbv(list.Get(), list_state::kGraphics, 11, at);
            if (census::busy()) census::before_draw(list.Get(), pipeline, false, 6, 1, 0, 0);
            list->DrawInstanced(6, 1, 0, 0);
            if (census::busy()) census::after_draw(list.Get());
        }
    };
    const auto frame = [&] {
        if (FAILED(allocator->Reset()) || FAILED(list->Reset(allocator.Get(), nullptr))) return false;
        census::on_list_reset(list.Get());
        list_state::on_reset(list.Get(), nullptr);
        const D3D12_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
        const D3D12_RECT rect{0, 0, 64, 64};
        list->SetGraphicsRootSignature(signature.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &rect);
        list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        pass(census::Pass::Prepass, first.Get());
        pass(census::Pass::None, first.Get());  // autre passe : ne compte pas
        pass(census::Pass::Scene, second.Get());
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        if (FAILED(fence->SetEventOnCompletion(value, nullptr))) return false;
        census::on_present(queue.Get());
        return true;
    };
    std::ofstream(folder + L"hidden.txt") << "essai 2 0.05";

    // Deux relevés dans le même fichier.
    std::vector<Line> lines;
    unsigned ends = 0;
    for (int turn = 0; turn < 600 && ends < 2; ++turn) {
        CHECK(frame());
        Sleep(5);
        lines.clear();
        ends = 0;
        std::ifstream file(result);
        std::string text;
        while (std::getline(file, text)) {
            if (text == "end") ++ends;
            if (text[0] != 'p' && text[0] != 's') continue;
            std::istringstream words(text);
            Line l;
            CHECK(words >> l.pass >> l.vertex >> l.pixel >> l.compare >> l.writes >> l.blends >> l.count >>
                  l.instances >> l.mesh >> l.object >> l.visible >> l.vertices >> l.primitives >> l.pixels);
            lines.push_back(l);
        }
    }
    DeleteFileW(result.c_str());
    CHECK(ends == 2);
    CHECK(lines.size() == 20);
    for (int i = 0; i < 3 && census::busy(); ++i) CHECK(frame());
    CHECK(!census::busy());
    for (size_t start = 0; start < 20; start += 10) {
        const Line* p = &lines[start];
        const Line* s = p + 5;
        for (int i = 0; i < 5; ++i) {
            CHECK(p[i].pass == 'p' && s[i].pass == 's' && p[i].count == 6 && p[i].instances == 1);
            CHECK(p[i].compare == D3D12_COMPARISON_FUNC_LESS_EQUAL && p[i].writes == 1 && p[i].blends == 0);
            CHECK(s[i].compare == D3D12_COMPARISON_FUNC_EQUAL && s[i].writes == 0);
            CHECK(p[i].vertex == "000000000000000a" && s[i].pixel == "000000000000000d");
            CHECK(p[i].mesh == s[i].mesh && p[i].object == s[i].object);  // le même objet dans les deux passes
            for (int k = 0; k < i; ++k) CHECK(p[i].object != p[k].object);
        }
        CHECK(p[0].visible > 0 && p[1].visible == 1024 && p[2].visible == 0 && p[3].visible == 0 && p[4].visible == 256);
        CHECK(s[0].visible == 0 && s[1].visible == 1024 && s[2].visible == 0 && s[3].visible == 0 && s[4].visible == 256);
        CHECK(p[2].primitives > 0 && p[3].primitives == 0);  // caché, et hors champ
        CHECK(p[3].vertices > 0);
    }
    std::printf("ok\n");
    return 0;
}
