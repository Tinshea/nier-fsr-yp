// Combien coûte chaque interception du plugin, hors jeu. Pas un test : à lancer à la main.
//   hook_bench <nier_fsr.dll> <dossier des shaders relevés> [images] [tout|court] [carte]
// Le plugin est copié dans un dossier à part, avec ses réglages par défaut. La même image est enregistrée par la vtable
// (interceptée) puis par les fonctions d'origine, gardées avant de charger le plugin : la différence est notre coût. Comme
// dans le jeu (relevés), toute l'image tient dans une command list, donc sur un seul fil. Rien n'est envoyé à la carte.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "entry/nams_abi.h"
#include "hooks/slots.h"

using Microsoft::WRL::ComPtr;
namespace slot = hooks::slot;

#define CHECK(condition)                                                  \
    do {                                                                  \
        if (!(condition)) {                                               \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition);   \
            std::exit(1);                                                 \
        }                                                                 \
    } while (0)

namespace {

constexpr UINT kRoots = 25;
constexpr UINT kMeshes = 600;
constexpr UINT kIndices = 3000;
constexpr UINT kSide = 2048;

ComPtr<ID3D12Device> device;
std::vector<void*> g_raw;  // vtable d'origine de la command list

std::vector<char> load(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

double now_us() {
    static const double frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart) / 1e6;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / frequency;
}

// Le quart le plus rapide : le reste de la machine ne fait que rallonger.
double typical(std::vector<double> v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 4, v.end());
    return v[v.size() / 4];
}

ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, UINT64 size) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> out;
    CHECK(SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc,
        type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&out))));
    return out;
}

ComPtr<ID3D12Resource> texture(UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> out;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                    nullptr, IID_PPV_ARGS(&out))));
    return out;
}

// Les appels du jeu, par la vtable en place ou par celle d'origine.
struct Calls {
    ID3D12GraphicsCommandList* list;
    void* const* table;
    template <typename... Args>
    void call(unsigned index, Args... args) const {
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, Args...)>(table[index])(list, args...);
    }
    void pipeline(ID3D12PipelineState* p) const { call(slot::kListSetPipelineState, p); }
    void cbv(UINT root, D3D12_GPU_VIRTUAL_ADDRESS at) const { call(slot::kListSetGraphicsRootCbv, root, at); }
    void vertices(const D3D12_VERTEX_BUFFER_VIEW* v) const { call(slot::kListIASetVertexBuffers, UINT{0}, UINT{1}, v); }
    void indices(const D3D12_INDEX_BUFFER_VIEW* v) const { call(slot::kListIASetIndexBuffer, v); }
    void draw(UINT count) const { call(slot::kListDrawIndexedInstanced, count, UINT{1}, UINT{0}, INT{0}, UINT{0}); }
};

}  // namespace

int main(int argc, char** argv) {
    CHECK(argc >= 3);
    const int frames = argc > 3 ? std::atoi(argv[3]) : 300;
    const std::filesystem::path shaders = argv[2];
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    // Sur la vraie carte, les constantes sont dans une mémoire lente à relire : le tri coûte plus. Jeu fermé.
    const bool hardware = argc > 5;
    IDXGIAdapter* adapter = hardware ? nullptr : warp.Get();
    {
        // Avant le plugin : les fonctions d'origine.
        ComPtr<ID3D12Device> first;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        CHECK(SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&first))));
        CHECK(SUCCEEDED(first->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
        CHECK(SUCCEEDED(first->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                                 IID_PPV_ARGS(&list))));
        void** table = *reinterpret_cast<void***>(list.Get());
        g_raw.assign(table, table + 60);
    }

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::filesystem::path folder = std::filesystem::path(temp) / (L"nier_fsr_hook_bench_" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    const auto dll = folder / L"nier_fsr.dll";
    std::filesystem::copy_file(argv[1], dll);
    std::ofstream(folder / L"nier_fsr_keephooks.flag").put('1');  // sans FSR ni génération d'images, elles seraient rendues
    const HMODULE module = LoadLibraryW(dll.c_str());
    CHECK(module != nullptr);
    const auto entry =
        reinterpret_cast<const nams::PluginTable* (*)(const void*)>(GetProcAddress(module, "nams_plugin_entry"));
    CHECK(entry != nullptr);
    struct {
        nams::HostHeader header;
        unsigned char rest[0x50 - sizeof(nams::HostHeader)];
    } host{{0x50, 1, 0x200}, {}};
    CHECK(entry(&host) != nullptr);

    factory.Reset();
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    ComPtr<ID3D12CommandQueue> queue;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    const HWND window = CreateWindowExW(0, L"STATIC", L"hook_bench", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr,
                                        nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC1 chain_desc{};
    chain_desc.Width = 320;
    chain_desc.Height = 200;
    chain_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    chain_desc.SampleDesc.Count = 1;
    chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain_desc.BufferCount = 2;
    chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain;
    CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), window, &chain_desc, nullptr, nullptr, &chain)));

    // Comme le jeu : un bloc de constantes par paramètre.
    D3D12_ROOT_PARAMETER parameters[kRoots + 1]{};
    for (UINT i = 0; i < kRoots; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = i < 14 ? i : i - 14;
        parameters[i].Descriptor.RegisterSpace = i < 14 ? 0 : 1;
    }
    const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 16, 0, 0, 0};
    parameters[kRoots].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[kRoots].DescriptorTable = {1, &range};
    const D3D12_ROOT_SIGNATURE_DESC signature_desc{kRoots + 1, parameters, 0, nullptr,
                                                   D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3D12RootSignature> signature, signature2;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature))));

    const auto shadow_vs = load(shaders / "86c1ddecf74acb7e.cso"), shadow_ps = load(shaders / "22da10b4f9af267c.cso");
    const auto view_vs = load(shaders / "a395e0e4bbd7e477.cso"), view_ps = load(shaders / "9197666cbe537b48.cso");
    CHECK(!shadow_vs.empty() && !shadow_ps.empty() && !view_vs.empty() && !view_ps.empty());
    const D3D12_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                           D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    const auto pipeline = [&](const std::vector<char>& vs, const std::vector<char>& ps, DXGI_FORMAT depth, int bias) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = signature.Get();
        desc.VS = {vs.data(), vs.size()};
        desc.PS = {ps.data(), ps.size()};
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.RasterizerState.DepthBias = bias;  // pour en faire plusieurs différents
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.InputLayout = {&element, 1};
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
        desc.DSVFormat = depth;
        desc.SampleDesc.Count = 1;
        ComPtr<ID3D12PipelineState> out;
        CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&out))));
        return out;
    };
    std::vector<ComPtr<ID3D12PipelineState>> shadow_pipelines, view_pipelines;
    for (int i = 0; i < 8; ++i) {
        shadow_pipelines.push_back(pipeline(shadow_vs, shadow_ps, DXGI_FORMAT_D32_FLOAT, i));
        view_pipelines.push_back(pipeline(view_vs, view_ps, DXGI_FORMAT_D24_UNORM_S8_UINT, i));
    }

    const auto atlas = texture(kSide, kSide, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const auto atlas_depth = texture(kSide, kSide, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    const auto linear = texture(320, 200, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const auto depth = texture(320, 200, DXGI_FORMAT_D24_UNORM_S8_UINT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    const auto heap_of = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, bool visible) {
        const D3D12_DESCRIPTOR_HEAP_DESC desc{type, count, visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
                                                                   : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        ComPtr<ID3D12DescriptorHeap> out;
        CHECK(SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&out))));
        return out;
    };
    const auto rtvs = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, false), dsvs = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2, false);
    const auto cpu_views = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, false);
    const auto views = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, true);
    D3D12_CPU_DESCRIPTOR_HANDLE atlas_rtv = rtvs->GetCPUDescriptorHandleForHeapStart(), linear_rtv = atlas_rtv;
    linear_rtv.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE atlas_dsv = dsvs->GetCPUDescriptorHandleForHeapStart(), depth_dsv = atlas_dsv;
    depth_dsv.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    device->CreateRenderTargetView(atlas.Get(), nullptr, atlas_rtv);
    device->CreateRenderTargetView(linear.Get(), nullptr, linear_rtv);
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(atlas_depth.Get(), &dsv, atlas_dsv);
    device->CreateDepthStencilView(depth.Get(), nullptr, depth_dsv);
    device->CreateShaderResourceView(atlas.Get(), nullptr, cpu_views->GetCPUDescriptorHandleForHeapStart());

    // Objets : des triangles plats, chacun à sa place dans un grand tampon de la carte.
    constexpr UINT64 kMesh = 16384;
    const auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD, kMesh * kMeshes), mesh = buffer(D3D12_HEAP_TYPE_DEFAULT, kMesh * kMeshes);
    char* bytes = nullptr;
    CHECK(SUCCEEDED(upload->Map(0, nullptr, reinterpret_cast<void**>(&bytes))));
    for (UINT m = 0; m < kMeshes; ++m) {
        std::vector<float> points;
        for (UINT v = 0; v < 600; ++v) {
            const float a = static_cast<float>((v * 37 + m) % 101) / 101.0f, b = static_cast<float>((v * 53) % 97) / 97.0f;
            points.insert(points.end(), {a - 0.5f, b - 0.5f, 0.5f});
        }
        std::vector<UINT16> indices;
        for (UINT i = 0; i < kIndices; ++i) indices.push_back(static_cast<UINT16>((i * 7 + i / 3) % 600));
        std::memcpy(bytes + m * kMesh, points.data(), points.size() * 4);
        std::memcpy(bytes + m * kMesh + 8192, indices.data(), indices.size() * 2);
    }
    // Constantes : blocs de 256 octets. 0 : caméra, 1 à 4 : cascades, 5 : ombres (cb10), 64 et plus : objets.
    const auto constants = buffer(D3D12_HEAP_TYPE_UPLOAD, 256 * 8192);
    char* values = nullptr;
    CHECK(SUCCEEDED(constants->Map(0, nullptr, reinterpret_cast<void**>(&values))));
    std::memset(values, 0, 256 * 8192);
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (UINT i = 0; i < 8192; ++i) {
        if (i >= 5 && i < 64) continue;
        std::memcpy(values + i * 256, identity, sizeof(identity));
        std::memcpy(values + i * 256 + 64, identity, sizeof(identity));
        if (i >= 64 && (i - 64) % 6 == 0) reinterpret_cast<float*>(values + i * 256)[3] = 5;  // un gros sur deux hors du carré
    }
    float block[23 * 4] = {10, 20, 40, 80, 1, 1, 1, 1, 1, 1, 1, 1};
    for (int m = 3; m < 23; m += 4) std::memcpy(block + m * 4, identity, sizeof(identity));
    std::memcpy(values + 5 * 256, block, sizeof(block));
    const D3D12_GPU_VIRTUAL_ADDRESS cb = constants->GetGPUVirtualAddress(), vb = mesh->GetGPUVirtualAddress();

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
    list->CopyBufferRegion(mesh.Get(), 0, upload.Get(), 0, kMesh * kMeshes);
    CHECK(SUCCEEDED(list->Close()));
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    CHECK(SUCCEEDED(queue->Signal(fence.Get(), 1)) && SUCCEEDED(fence->SetEventOnCompletion(1, nullptr)));
    void* const* hooked = *reinterpret_cast<void***>(list.Get());
    CHECK(hooked[slot::kListDrawIndexedInstanced] != g_raw[slot::kListDrawIndexedInstanced]);

    std::vector<D3D12_VERTEX_BUFFER_VIEW> vertex_views;
    std::vector<D3D12_INDEX_BUFFER_VIEW> index_views;
    for (UINT m = 0; m < kMeshes; ++m) {
        vertex_views.push_back({vb + m * kMesh, 7200, 12});
        index_views.push_back({vb + m * kMesh + 8192, kIndices * 2, DXGI_FORMAT_R16_UINT});
    }
    ID3D12DescriptorHeap* heaps[] = {views.Get()};
    const D3D12_GPU_DESCRIPTOR_HANDLE table = views->GetGPUDescriptorHandleForHeapStart();
    const D3D12_RECT scissor{0, 0, 16384, 16384};

    const auto targets = [&](const Calls& c, bool shadows) {
        const D3D12_CPU_DESCRIPTOR_HANDLE* rtv = shadows ? &atlas_rtv : &linear_rtv;
        const D3D12_CPU_DESCRIPTOR_HANDLE* dsv_view = shadows ? &atlas_dsv : &depth_dsv;
        c.call(slot::kListOMSetRenderTargets, UINT{1}, rtv, BOOL{FALSE}, dsv_view);
    };
    const auto start = [&](const Calls& c) {
        c.call(slot::kListSetDescriptorHeaps, UINT{1}, static_cast<ID3D12DescriptorHeap* const*>(heaps));
        c.call(slot::kListSetGraphicsRootSignature, signature.Get());
        c.call(slot::kListIASetPrimitiveTopology, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c.call(slot::kListRSSetScissorRects, UINT{1}, &scissor);
    };
    const auto square = [&](const Calls& c, UINT cascade) {
        const float half = kSide / 2.0f;
        const D3D12_VIEWPORT v{(cascade & 1) * half, (cascade >> 1) * half, half, half, 0, 1};
        c.call(slot::kListRSSetViewports, UINT{1}, &v);
    };
    // Le travail du jeu entre deux dessins chasse nos données des caches : imité par des lectures éparpillées.
    std::vector<char> other(32u << 20, 1);
    bool cold = false;
    unsigned spot = 1, sum = 0;
    const auto disturb = [&] {
        for (int i = 0; cold && i < 48; ++i) {
            spot = spot * 1664525 + 1013904223;
            sum += static_cast<unsigned>(other[spot % other.size()]);
        }
    };
    unsigned calls = 0;
    // Un dessin du jeu et ce qu'il branche. Un dessin sur quatre change de pipeline, un sur deux de textures.
    const auto object = [&](const Calls& c, UINT i, const std::vector<ComPtr<ID3D12PipelineState>>& pipelines) {
        const UINT m = i % kMeshes;
        disturb();
        if (i % 4 == 0) c.pipeline(pipelines[i / 4 % pipelines.size()].Get());
        if (i % 2 == 0) c.call(slot::kListSetGraphicsRootTable, UINT{kRoots}, table);
        c.cbv(11, cb + (64 + i) * 256);
        c.vertices(&vertex_views[m]);
        c.indices(&index_views[m]);
        c.draw(i % 3 ? 600 : kIndices);  // un sur trois est assez gros pour le tri
        calls += 4 + (i % 4 == 0) + (i % 2 == 0);
    };
    const auto frame = [&](const Calls& c) {
        calls = 0;
        start(c);
        targets(c, false);
        const D3D12_VIEWPORT screen{0, 0, 320, 200, 0, 1};
        c.call(slot::kListRSSetViewports, UINT{1}, &screen);
        c.cbv(0, cb);
        for (UINT i = 0; i < 500; ++i) object(c, i, view_pipelines);
        targets(c, true);
        const FLOAT white[4] = {1, 1, 1, 1};
        c.call(slot::kListClearRenderTargetView, atlas_rtv, static_cast<const FLOAT*>(white), UINT{0},
               static_cast<const D3D12_RECT*>(nullptr));
        c.call(slot::kListClearDepthStencilView, atlas_dsv, D3D12_CLEAR_FLAG_DEPTH, FLOAT{1}, UINT8{0}, UINT{0},
               static_cast<const D3D12_RECT*>(nullptr));
        for (UINT cascade = 0; cascade < 4; ++cascade) {
            square(c, cascade);
            c.cbv(5, cb + (1 + cascade) * 256);
            for (UINT i = 0; i < 450; ++i) object(c, i, shadow_pipelines);
        }
        targets(c, false);
        c.call(slot::kListRSSetViewports, UINT{1}, &screen);
        for (UINT i = 0; i < 700; ++i) {  // la scène rebranche le bloc des ombres et la caméra
            if (i % 4 == 0) {
                c.cbv(10, cb + 5 * 256);
                c.cbv(0, cb);
                calls += 2;
            }
            object(c, i, view_pipelines);
        }
    };

    const auto reset = [&] {
        CHECK(SUCCEEDED(allocator->Reset()));
        CHECK(SUCCEEDED(list->Reset(allocator.Get(), nullptr)));
    };
    const Calls by_hook{list.Get(), hooked}, by_raw{list.Get(), g_raw.data()};
    for (int i = 0; i < 400; ++i) {  // le plugin apprend les objets et prépare les modèles allégés
        reset();
        frame(by_hook);
        CHECK(SUCCEEDED(list->Close()));
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        if (i % 20 == 0) Sleep(5);
    }
    for (const bool far_away : {false, true}) {
        cold = far_away;
        std::vector<double> with, without;
        for (int i = 0; i < frames; ++i) {
            for (const bool hook : {true, false}) {
                reset();
                const double before = now_us();
                frame(hook ? by_hook : by_raw);
                (hook ? with : without).push_back(now_us() - before);
                CHECK(SUCCEEDED(list->Close()));
                if (hook) CHECK(SUCCEEDED(chain->Present(0, 0)));
            }
        }
        const double ours = typical(with) - typical(without);
        std::printf("image, caches %s : %u appels, %.0f us avec le plugin, %.0f sans : %.0f us a nous, %.0f ns par appel\n",
                    cold ? "froids" : "chauds", calls, typical(with), typical(without), ours, ours * 1000 / calls);
    }
    cold = false;
    if (sum == 1) std::puts("");  // les lectures ne doivent pas disparaître

    if (argc > 4 && std::string(argv[4]) == "court") {  // seulement l'image
        std::fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 0);
    }

    // Chaque sorte d'appel seule, dans une cascade proche puis dans l'image.
    for (const bool shadows : {true, false}) {
        std::printf("-- %s\n", shadows ? "ombres" : "pre-passe");
        const auto& pipelines = shadows ? shadow_pipelines : view_pipelines;
        struct Kind {
            const char* name;
            std::function<void(const Calls&, UINT)> call;
        };
        const Kind kinds[] = {
            {"pipeline", [&](const Calls& c, UINT i) { c.pipeline(pipelines[i % 8].Get()); }},
            {"cbv 11", [&](const Calls& c, UINT i) { c.cbv(11, cb + (64 + i) * 256); }},
            {"cbv 10", [&](const Calls& c, UINT) { c.cbv(10, cb + 5 * 256); }},
            {"table", [&](const Calls& c, UINT) { c.call(slot::kListSetGraphicsRootTable, UINT{kRoots}, table); }},
            {"sommets", [&](const Calls& c, UINT i) { c.vertices(&vertex_views[i % kMeshes]); }},
            {"indices", [&](const Calls& c, UINT i) { c.indices(&index_views[i % kMeshes]); }},
            {"topologie", [&](const Calls& c, UINT) { c.call(slot::kListIASetPrimitiveTopology, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); }},
            {"viewport", [&](const Calls& c, UINT) { square(c, 0); }},
            {"petit dessin", [&](const Calls& c, UINT) { c.draw(600); }},
            {"gros dessin", [&](const Calls& c, UINT i) {
                 c.cbv(11, cb + (64 + i) * 256);
                 c.vertices(&vertex_views[i % kMeshes]);
                 c.indices(&index_views[i % kMeshes]);
                 c.draw(kIndices);
             }},
        };
        for (const Kind& kind : kinds) {
            std::vector<double> sums[2];
            for (int round = 0; round < 41; ++round) {
                for (const bool hook : {true, false}) {
                    const Calls& c = hook ? by_hook : by_raw;
                    reset();
                    start(by_hook);
                    targets(by_hook, shadows);
                    square(by_hook, 0);
                    by_hook.cbv(0, cb);
                    by_hook.cbv(5, cb + 256);
                    by_hook.pipeline(pipelines[0].Get());
                    by_hook.vertices(&vertex_views[0]);
                    by_hook.indices(&index_views[0]);
                    const double before = now_us();
                    for (UINT i = 0; i < 1200; ++i) kind.call(c, i);
                    sums[hook].push_back(now_us() - before);
                    CHECK(SUCCEEDED(list->Close()));
                    if (hook) CHECK(SUCCEEDED(chain->Present(0, 0)));
                }
            }
            std::printf("%-13s %6.0f ns a nous (%.0f avec, %.0f sans)\n", kind.name,
                        (typical(sums[1]) - typical(sums[0])) / 1.2, typical(sums[1]) / 1.2, typical(sums[0]) / 1.2);
        }
    }
    for (int i = 0; i < 1500; ++i) {  // le compteur du plugin, pour comparer
        reset();
        frame(by_hook);
        CHECK(SUCCEEDED(list->Close()));
        CHECK(SUCCEEDED(chain->Present(0, 0)));
    }
    Sleep(500);
    std::ifstream log(folder / L"nier_fsr.log");
    std::string line, kept[4];
    while (std::getline(log, line)) {
        if (line.find("plugin sur 1500") != std::string::npos) kept[0] = line;
        if (line.find("tri des ombres sur") != std::string::npos) kept[1] = line;
        if (line.find("s sur 1500 images, par image : ") != std::string::npos && line.find("crites") != std::string::npos) kept[2] = line;
        if (line.find("une cascade lointaine gard") != std::string::npos) kept[3] = line;
    }
    for (const std::string& l : kept) std::printf("%s\n", l.c_str());
    std::fflush(stdout);
    // La DLL reste chargée : le dossier est laissé, Windows ne l'efface pas tant qu'elle sert.
    std::printf("dossier : %ls\n", folder.c_str());
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);
}
