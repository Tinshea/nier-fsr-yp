// Les ombres écrites une seule fois, sur de vrais dessins de la carte graphique logicielle (WARP) : cascades, puis une
// surface qui lit la copie comme le shader du jeu. L'image doit rester la même, et la copie ne plus être touchée.
// « shadow_once_test shader <174bec2e….cso> » : à la main, retouche aussi le vrai shader du jeu.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "capture/shader_patch.h"
#include "diag/log.h"
#include "fsr/shadow_once.h"

#define CHECK(condition)                                      \
    if (!(condition)) {                                       \
        std::printf("ligne %d : %s\n", __LINE__, #condition); \
        return 1;                                             \
    }

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kAtlas = 2048, kPicture = 256;
constexpr uint64_t kSolid = 0x22da10b4f9af267c, kCutout = 0xf9190aacf989b6fb, kReader = 0x174bec2e559b1339;

// `at` : centre et profondeur, `size` : demi-taille. Le lecteur couvre l'écran à la profondeur at.z vue de la lumière.
const char kSource[] = R"(
cbuffer W : register(b0) { float4 at; float4 size; };
Texture2D copy : register(t11);
SamplerState point_clamp : register(s11);
struct Out { float4 p : SV_Position; float3 z : Z; };
Out vs(uint i : SV_VertexID) {
    float2 c = float2(i & 1, i >> 1) * 2 - 1;
    Out o; o.p = float4(c * size.xy + at.xy, at.z, 1); o.z = o.p.xyz; return o;
}
float4 bias(float z) { return float4(z - (min(max(abs(ddx_coarse(z)), abs(ddy_coarse(z))), 1) * 0.4 + 0.0001), 0, 0, 1); }
float4 solid(Out i) : SV_Target { return bias(i.z.z); }
float4 cutout(Out i) : SV_Target { if (frac(i.p.x / 64) < 0.5) discard; return bias(i.z.z); }
struct Far { float4 p : SV_Position; float4 a : A0; float4 b : A1; float4 c : A2; float4 d : A3; float4 e : A4; float4 f : A5; float4 light : L; };
Far vs_read(uint i : SV_VertexID) {
    float2 c = float2(i & 1, i >> 1) * 2 - 1;
    Far o = (Far)0; o.p = float4(c, 0.5, 1); o.light = float4(c, at.z, 1) * 2; o.light.w = 2; return o;
}
float4 read(Far i) : SV_Target {
    float3 p = i.light.xyz / i.light.w;
    float2 uv = p.xy * float2(0.5, -0.5) + 0.5;
    const float h = 0.5 / 2048;
    float lit = copy.Sample(point_clamp, uv + float2(h, h)).x >= p.z ? 2 : 1;
    lit += copy.Sample(point_clamp, uv + float2(h, -h)).x >= p.z ? 1 : 0;
    lit += copy.Sample(point_clamp, uv + float2(-h, h)).x >= p.z ? 1 : 0;
    lit += copy.Sample(point_clamp, uv + float2(-h, -h)).x >= p.z ? 1 : 0;
    return lit / 5;
}
)";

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

ComPtr<ID3D12Resource> square(UINT side, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = side;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return make(D3D12_HEAP_TYPE_DEFAULT, desc, state);
}

ComPtr<ID3D12DescriptorHeap> heap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, bool visible = false) {
    const D3D12_DESCRIPTOR_HEAP_DESC desc{
        type, count, visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> out;
    device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&out));
    return out;
}

D3D12_CPU_DESCRIPTOR_HANDLE at(const ComPtr<ID3D12DescriptorHeap>& of, UINT index, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    D3D12_CPU_DESCRIPTOR_HANDLE handle = of->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * device->GetDescriptorHandleIncrementSize(type);
    return handle;
}

bool finish() {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), ++fence_value);
    return SUCCEEDED(fence->SetEventOnCompletion(fence_value, nullptr));  // attend
}

ComPtr<ID3DBlob> compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, entry, target, 0, 0, &code, &errors))) {
        std::printf("%s : %s\n", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
    }
    return code;
}

// Les cascades et leur copie, comme NAMS les range : une vue dans un tas du processeur, recopiée à chaque image.
struct Atlas {
    ComPtr<ID3D12Resource> color, depth;
    bool make() {
        color = square(kAtlas, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        depth = square(kAtlas, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return color && depth;
    }
};

}  // namespace

int main(int argc, char** argv) {
    diag::open_log();
    if (argc > 2 && std::string(argv[1]) == "shader") {
        std::ifstream file(argv[2], std::ios::binary);
        const std::vector<char> code{std::istreambuf_iterator<char>(file), {}};
        std::vector<uint8_t> patched;
        CHECK(capture::shader_patch::bias_shadow_compare(code.data(), code.size(), shadow_once::kBias, patched));
        ComPtr<ID3DBlob> text;
        CHECK(SUCCEEDED(D3DDisassemble(patched.data(), patched.size(), 0, nullptr, &text)));
        const std::string lines(static_cast<const char*>(text->GetBufferPointer()));
        const size_t where = lines.find("div r10.xyz, v7.xyzx, v7.wwww");
        CHECK(where != std::string::npos && patched.size() == code.size() + 40);
        std::printf("%s\n", lines.substr(where, 160).c_str());
        return 0;
    }
    ComPtr<ID3D12Debug> debug;  // présent seulement si les « outils graphiques » de Windows sont installés
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    shadow_once::on_device(device.Get());

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 11, 0, 0};
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, 8};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ShaderRegister = 11;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    const D3D12_ROOT_SIGNATURE_DESC signature_desc{2, parameters, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));

    // Pipelines du jeu : plein, découpé, inconnu (même dessin que le plein), lecteur.
    const auto vs = compile("vs", "vs_5_0"), solid = compile("solid", "ps_5_0"), cutout = compile("cutout", "ps_5_0"),
               vs_read = compile("vs_read", "vs_5_0"), read = compile("read", "ps_5_0");
    CHECK(vs && solid && cutout && vs_read && read);
    std::vector<uint8_t> patched;
    CHECK(capture::shader_patch::bias_shadow_compare(read->GetBufferPointer(), read->GetBufferSize(), 0.0001f, patched));
    CHECK(!capture::shader_patch::bias_shadow_compare(solid->GetBufferPointer(), solid->GetBufferSize(), 0.0001f, patched));
    ComPtr<ID3D12PipelineState> pipelines[4];
    D3D12_GRAPHICS_PIPELINE_STATE_DESC reader_desc{};
    for (int i = 0; i < 4; ++i) {
        const ComPtr<ID3DBlob>& v = i == 3 ? vs_read : vs;
        const ComPtr<ID3DBlob>& p = i == 1 ? cutout : i == 3 ? read : solid;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = signature.Get();
        desc.VS = {v->GetBufferPointer(), v->GetBufferSize()};
        desc.PS = {p->GetBufferPointer(), p->GetBufferSize()};
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = i < 3;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
        desc.DSVFormat = i < 3 ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipelines[i]))));
        constexpr uint64_t prints[] = {kSolid, kCutout, 0x1234, kReader};
        shadow_once::on_pipeline(device.Get(), pipelines[i].Get(), desc, prints[i]);
        reader_desc = desc;  // le dernier
    }

    constexpr auto kSrv = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    const auto rtv = heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2), dsv = heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1),
               views = heap(kSrv, 4), table = heap(kSrv, 1, true);
    const auto picture_target = square(kPicture, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                       D3D12_RESOURCE_STATE_RENDER_TARGET);
    CHECK(rtv && dsv && views && table && picture_target);
    const auto color_view = at(rtv, 0, D3D12_DESCRIPTOR_HEAP_TYPE_RTV), out_view = at(rtv, 1, D3D12_DESCRIPTOR_HEAP_TYPE_RTV),
               depth_view = dsv->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(picture_target.Get(), nullptr, out_view);
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;

    D3D12_RESOURCE_DESC readback_desc{};
    readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readback_desc.Width = static_cast<UINT64>(kAtlas) * kAtlas * 4;
    readback_desc.Height = readback_desc.DepthOrArraySize = readback_desc.MipLevels = 1;
    readback_desc.SampleDesc.Count = 1;
    readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto readback = make(D3D12_HEAP_TYPE_READBACK, readback_desc, D3D12_RESOURCE_STATE_COPY_DEST);
    CHECK(readback);

    Atlas atlas;
    const auto install = [&] {
        if (!atlas.make()) return false;
        device->CreateRenderTargetView(atlas.color.Get(), nullptr, color_view);
        D3D12_DEPTH_STENCIL_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_D32_FLOAT;
        desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(atlas.depth.Get(), &desc, depth_view);
        device->CreateShaderResourceView(atlas.color.Get(), &srv, at(views, 0, kSrv));  // vue par l'accroche
        return true;
    };
    CHECK(install());

    UINT view_used = 0;
    // Ouverture de la copie à toutes les étapes (vu en jeu) : 1 d'un coup, 2 en deux fois, 3 dans le même lot que la
    // profondeur, 4 d'un coup puis le jeu ouvre aussi la profondeur.
    int wide = 0;
    D3D12_RESOURCE_STATES color_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, depth_state = color_state;
    bool late_depth = false;   // la copie devient lisible avant la profondeur
    bool with_unknown = true;
    std::vector<float> picture;
    float copied = 0;  // la copie, là où l'objet inconnu ne passe pas : 1 effacée, sinon la valeur du plein
    // Une image : ce que le jeu demande, passé par le module comme le fait capture/frame_graph.
    const auto frame = [&]() -> bool {
        allocator->Reset();
        if (FAILED(list->Reset(allocator.Get(), nullptr))) return false;
        ID3D12GraphicsCommandList* l = list.Get();
        shadow_once::on_list_reset(l);
        const auto post = [&](UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
            const auto* changed = shadow_once::active() ? shadow_once::on_barriers(count, barriers) : nullptr;
            if (!changed) {
                l->ResourceBarrier(count, barriers);
            } else if (!changed->empty()) {
                l->ResourceBarrier(static_cast<UINT>(changed->size()), changed->data());
            }
        };
        const auto barrier = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
            post(1, &b);
        };
        const auto draw = [&](int pipeline, float x, float z, float size) {
            const float constants[8] = {x, 0, z, 0, size, size, 0, 0};
            l->SetGraphicsRoot32BitConstants(0, 8, constants, 0);
            ID3D12PipelineState* chosen =
                shadow_once::active() ? shadow_once::choose(l, pipelines[pipeline].Get()) : nullptr;
            l->SetPipelineState(chosen ? chosen : pipelines[pipeline].Get());
            l->DrawInstanced(4, 1, 0, 0);
        };
        constexpr auto kShader = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto kEverywhere = kShader | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        barrier(atlas.color.Get(), color_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        barrier(atlas.depth.Get(), depth_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ID3D12DescriptorHeap* heaps[] = {table.Get()};
        l->SetDescriptorHeaps(1, heaps);
        l->SetGraphicsRootSignature(signature.Get());
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        const float white[4] = {1, 1, 1, 1};
        if (!shadow_once::skip_clear(atlas.color.Get())) l->ClearRenderTargetView(color_view, white, 0, nullptr);
        l->ClearDepthStencilView(depth_view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        const bool alone = shadow_once::active() && shadow_once::on_targets(l, atlas.color.Get(), atlas.depth.Get(),
                                                                            &color_view, &depth_view);
        l->OMSetRenderTargets(alone ? 0 : 1, alone ? nullptr : &color_view, FALSE, &depth_view);
        const D3D12_VIEWPORT big{0, 0, kAtlas, kAtlas, 0, 1};
        const D3D12_RECT all{0, 0, kAtlas, kAtlas};
        l->RSSetViewports(1, &big);
        l->RSSetScissorRects(1, &all);
        draw(0, -0.6f, 0.3f, 0.2f);
        if (with_unknown) draw(2, 0.0f, 0.4f, 0.1f);
        draw(1, 0.6f, 0.3f, 0.2f);
        draw(0, 0.6f, 0.50005f, 0.3f);  // à moins d'un décalage derrière le lecteur : seul le décalage décide
        color_state = wide ? kEverywhere : kShader;
        depth_state = wide == 4 ? kEverywhere : kShader;
        if (wide == 3) {
            D3D12_RESOURCE_BARRIER both[2]{};
            both[0].Transition = {atlas.depth.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_DEPTH_WRITE, kShader};
            both[1].Transition = {atlas.color.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET, kEverywhere};
            post(2, both);
        } else {
            if (!late_depth) barrier(atlas.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kShader);
            barrier(atlas.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, wide == 2 ? kShader : color_state);
            if (late_depth) barrier(atlas.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, kShader);
            if (wide == 2) barrier(atlas.color.Get(), kShader, kEverywhere);
            if (wide == 4) barrier(atlas.depth.Get(), kShader, kEverywhere);
        }

        device->CopyDescriptorsSimple(1, table->GetCPUDescriptorHandleForHeapStart(), at(views, view_used, kSrv), kSrv);
        if (shadow_once::active()) shadow_once::on_targets(l, picture_target.Get(), nullptr, &out_view, nullptr);
        l->OMSetRenderTargets(1, &out_view, FALSE, nullptr);
        const D3D12_VIEWPORT small_view{0, 0, kPicture, kPicture, 0, 1};
        l->RSSetViewports(1, &small_view);
        l->SetGraphicsRootDescriptorTable(1, table->GetGPUDescriptorHandleForHeapStart());
        draw(3, 0, 0.5f, 1);

        const auto copy = [&](ID3D12Resource* from, UINT side, const D3D12_BOX* box) {
            D3D12_TEXTURE_COPY_LOCATION source{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            D3D12_TEXTURE_COPY_LOCATION target{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
            target.PlacedFootprint.Offset = box ? 1024 * 1024 : 0;
            target.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, side, box ? 1u : side, 1, (side * 4 + 255) & ~255u};
            l->CopyTextureRegion(&target, 0, 0, 0, &source, box);
        };
        D3D12_RESOURCE_BARRIER b{};
        const auto plain = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            b.Transition = {resource, 0, from, to};
            l->ResourceBarrier(1, &b);
        };
        plain(picture_target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        copy(picture_target.Get(), kPicture, nullptr);
        plain(picture_target.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        plain(atlas.color.Get(), color_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        const D3D12_BOX middle{409, 1024, 0, 410, 1025, 1};  // centre du premier objet
        copy(atlas.color.Get(), 1, &middle);
        plain(atlas.color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, color_state);
        if (!finish()) return false;
        const char* data = nullptr;
        if (FAILED(readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<char**>(&data))))) return false;
        picture.resize(kPicture * kPicture);
        for (UINT y = 0; y < kPicture; ++y) std::memcpy(&picture[y * kPicture], data + y * 1024, kPicture * 4);
        std::memcpy(&copied, data + 1024 * 1024, 4);
        readback->Unmap(0, nullptr);
        return true;
    };

    // Référence : le jeu seul. Les trois réponses possibles doivent être dans l'image, sinon elle ne prouve rien.
    CHECK(!shadow_once::active() && frame());
    const std::vector<float> plain = picture;
    size_t dark = 0, light = 0;
    for (const float p : plain) {
        dark += p == 0.2f;
        light += p == 1.0f;
    }
    CHECK(dark > 3000 && light > 30000 && copied > 0.2998f && copied < 0.3f);

    const bool on = true, off = false;
    // Mise en route : les vues d'abord, la copie quelques images plus tard ; l'image ne change jamais.
    unsigned first = 0;
    for (unsigned i = 1; i <= 2 * shadow_once::kMargin; ++i) {
        shadow_once::on_present(false, &on);
        CHECK(shadow_once::active() && frame() && picture == plain);
        if (!first && shadow_once::take().skipping) first = i;
    }
    CHECK(first > shadow_once::kMargin && first <= shadow_once::kMargin + 3);
    shadow_once::take();
    CHECK(frame() && picture == plain);
    shadow_once::Counts counts = shadow_once::take();
    CHECK(counts.skipping && counts.alone == 3 && counts.untouched == 1 && counts.readers == 1 && counts.views == 1);

    // La copie n'est plus touchée : marquée d'une valeur à nous, elle la garde, et l'image ne change pas.
    allocator->Reset();
    CHECK(SUCCEEDED(list->Reset(allocator.Get(), nullptr)));
    {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {atlas.color.Get(), 0, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET};
        list->ResourceBarrier(1, &b);
        const float mark[4] = {0.125f, 0, 0, 0};
        list->ClearRenderTargetView(color_view, mark, 0, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
    }
    CHECK(finish() && frame() && copied == 0.125f && picture == plain);
    with_unknown = false;
    CHECK(frame() && copied == 0.125f);
    with_unknown = true;

    // Une vue créée maintenant montre aussi la profondeur ; une place reprise par autre chose n'est plus suivie.
    device->CreateShaderResourceView(atlas.color.Get(), &srv, at(views, 1, kSrv));
    view_used = 1;
    CHECK(frame() && picture == plain && shadow_once::take().views == 2);
    const auto other = square(64, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
    device->CreateShaderResourceView(other.Get(), &srv, at(views, 1, kSrv));
    CHECK(shadow_once::take().views == 1);
    view_used = 0;

    // Le réglage du menu suffit, et une mesure passe avant lui.
    shadow_once::on_present(true, nullptr);
    CHECK(shadow_once::take().skipping && shadow_once::active() && frame() && picture == plain);

    // Interceptions rendues au jeu puis reprises au milieu d'une liste : rien de noté ne sert encore.
    shadow_once::forget_all();
    CHECK(shadow_once::choose(list.Get(), pipelines[0].Get()) == nullptr);
    CHECK(frame() && picture == plain);

    // Arrêt : la copie est de nouveau écrite avant que les vues la montrent.
    for (unsigned i = 0; i <= 2 * shadow_once::kMargin; ++i) {
        shadow_once::on_present(false, &off);
        CHECK(frame() && picture == plain && copied > 0.2998f && copied < 0.3f);
    }
    CHECK(!shadow_once::active());

    // Copie ouverte à toutes les étapes, une image sur deux : la profondeur suit, rien n'est coupé, l'image ne change pas.
    for (unsigned i = 0; i < 20; ++i) {
        shadow_once::on_present(false, &on);
        CHECK(frame() && picture == plain);
    }
    for (const int kind : {1, 2, 3, 4}) {
        shadow_once::take();
        for (unsigned i = 0; i < 6; ++i) {
            wide = i % 2 ? 0 : kind;
            shadow_once::on_present(false, &on);
            CHECK(frame() && picture == plain);
        }
        counts = shadow_once::take();
        CHECK(counts.openings == 3 && counts.skipping && !counts.failed);
    }
    // Arrêt demandé alors que la profondeur est encore ouverte par nous : défait à la prochaine demande du jeu.
    wide = 1;
    for (unsigned i = 0; i <= 2 * shadow_once::kMargin; ++i) {
        shadow_once::on_present(false, &off);
        CHECK(frame() && picture == plain);
    }
    wide = 0;
    CHECK(frame() && picture == plain && !shadow_once::active());

    // Nouvelles textures en cours de route (réglage changé) : on recommence, sans image fausse.
    const auto run = [&](const bool& wanted, unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            shadow_once::on_present(false, &wanted);
            if (!frame() || picture != plain) return false;
        }
        return true;
    };
    CHECK(run(on, 20) && shadow_once::take().skipping);
    const Atlas before = atlas;  // gardées vivantes : deux adresses différentes
    color_state = depth_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    CHECK(install() && frame() && picture == plain && !shadow_once::take().skipping);
    CHECK(run(on, 20) && shadow_once::take().skipping && run(off, 20) && !shadow_once::active());

    // Un pipeline retenu comme inconnu, puis annoncé : suivi dès le dessin suivant.
    CHECK(run(on, 20) && shadow_once::choose(list.Get(), pipelines[2].Get()) == nullptr);
    shadow_once::on_pipeline(device.Get(), pipelines[2].Get(), reader_desc, kReader);
    CHECK(shadow_once::choose(list.Get(), pipelines[2].Get()) != nullptr);

    // Profondeur encore écrite quand la copie devient lisible : tout revient au jeu dans la même image.
    late_depth = true;
    CHECK(run(on, 20));
    counts = shadow_once::take();
    CHECK(counts.failed && !counts.skipping && !shadow_once::active());
    late_depth = false;
    CHECK(run(on, 12) && !shadow_once::active());

    ComPtr<ID3D12InfoQueue> messages;
    if (SUCCEEDED(device.As(&messages))) {
        unsigned errors = 0;
        for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            messages->GetMessage(i, nullptr, &size);
            std::vector<char> text(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(text.data());
            if (FAILED(messages->GetMessage(i, message, &size)) || message->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
            if (++errors <= 5) std::printf("%s\n", message->pDescription);
        }
        CHECK(errors == 0);
        std::printf("couche de vérification de Windows : aucune erreur\n");
    } else {
        std::printf("couche de vérification de Windows absente : erreurs D3D12 non vérifiées\n");
    }
    std::printf("ok\n");
    return 0;
}
