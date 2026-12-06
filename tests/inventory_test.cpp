// Inventaire des passes sur un vrai device : un descripteur copié dans un tas visible est bien retrouvé, avec
// les constantes, le viewport et le shader.
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "capture/constants.h"
#include "capture/inventory.h"
#include "diag/log.h"
#include "fsr/list_state.h"

using Microsoft::WRL::ComPtr;
namespace inventory = capture::inventory;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

const void* g_tracked = nullptr;

std::string namer(const void* resource) {
    return resource == g_tracked ? "T001 64x64 RGBA8" : std::string();
}

std::string read_file(const std::wstring& path) {
    std::string out;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") == 0 && file) {
        char buffer[4096];
        for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), file)) > 0;) {
            out.append(buffer, n);
        }
        std::fclose(file);
    }
    return out;
}

}  // namespace

int main() {
    diag::open_log();
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    CHECK(!inventory::active());
    inventory::install(device.Get(), &namer, true);
    CHECK(inventory::active());

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = 64;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    ComPtr<ID3D12Resource> texture;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))));
    g_tracked = texture.Get();

    // Comme le jeu : vue créée dans un tas du processeur, puis copiée dans le tas visible.
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> staging;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&staging))));
    heap_desc.NumDescriptors = 16;
    heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ComPtr<ID3D12DescriptorHeap> visible;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&visible))));
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    device->CreateShaderResourceView(texture.Get(), nullptr, staging->GetCPUDescriptorHandleForHeapStart());
    D3D12_CPU_DESCRIPTOR_HANDLE target = visible->GetCPUDescriptorHandleForHeapStart();
    target.ptr += 6 * static_cast<SIZE_T>(step);  // la table commence en 5 : registre t1
    device->CopyDescriptorsSimple(1, target, staging->GetCPUDescriptorHandleForHeapStart(),
                                  D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE table = visible->GetGPUDescriptorHandleForHeapStart();
    table.ptr += 5 * static_cast<UINT64>(step);

    const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[0].DescriptorTable = {1, &range};
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[1].Descriptor.ShaderRegister = 2;
    const D3D12_ROOT_SIGNATURE_DESC root{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    inventory::on_root_signature(signature.Get(), blob->GetBufferPointer(), blob->GetBufferSize());

    constexpr char kShader[] = "float4 main() : SV_Target { return 1; }";
    ComPtr<ID3DBlob> code;
    CHECK(SUCCEEDED(D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &code,
                               nullptr)));
    int fake_pipeline = 0;
    auto* pipeline = reinterpret_cast<ID3D12PipelineState*>(&fake_pipeline);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
    state.PS = {code->GetBufferPointer(), code->GetBufferSize()};
    state.SampleDesc.Count = 1;
    state.BlendState.RenderTarget[0].BlendEnable = TRUE;
    inventory::on_graphics_pipeline(pipeline, state);

    static unsigned char constant_data[256] = {0xab, 0xcd, 0xef};
    capture::constants::track(0x10000, sizeof(constant_data), constant_data);
    // Comme le jeu pour certaines constantes : remplies une fois par une copie vers la carte.
    inventory::on_buffer(0x20000, 4096, D3D12_HEAP_TYPE_DEFAULT);
    inventory::on_copy(0x20000 + 256, 0x10000, sizeof(constant_data));

    int fake_list = 0;
    list_state::on_reset(&fake_list, pipeline);
    list_state::on_signature(&fake_list, list_state::kGraphics, signature.Get());
    list_state::on_table(&fake_list, list_state::kGraphics, 0, table);
    list_state::on_cbv(&fake_list, list_state::kGraphics, 1, 0x10000);

    inventory::Pass pass;
    pass.targets = "T002 64x64 RGBA8";
    pass.depth = "-";
    pass.viewport = {0, 0, 64, 32, 0, 1};
    pass.scissor = {0, 0, 64, 32};
    inventory::begin();
    inventory::draw(&fake_list, pass, false);
    inventory::draw(&fake_list, pass, false);
    list_state::on_cbv(&fake_list, list_state::kGraphics, 1, 0x20000 + 256);
    pass.targets = "T003 64x64 RGBA8";
    inventory::draw(&fake_list, pass, false);
    // Adresses hors de tout tampon connu : avant le premier, juste après un tampon, bien après le dernier.
    int outside = 0;
    for (const D3D12_GPU_VIRTUAL_ADDRESS address : {0x100ull, 0x20000ull + 4096, 0x900000ull}) {
        list_state::on_cbv(&fake_list, list_state::kGraphics, 1, address);
        pass.targets = "T10" + std::to_string(outside++) + " 64x64 RGBA8";
        inventory::draw(&fake_list, pass, false);
    }
    const std::wstring folder = diag::directory();
    inventory::write(folder, 99);

    const std::string out = read_file(folder + L"nier_fsr_passes_99.jsonl");
    std::printf("%.600s\n", out.c_str());
    CHECK(out.find("\"name\":\"T001 64x64 RGBA8\"") != std::string::npos);
    CHECK(out.find("\"reg\":1,\"space\":0,\"stage\":\"ps\"") != std::string::npos);
    CHECK(out.find("\"heap\":\"inconnu\",\"from\":\"lu\",\"address\":\"10000\",\"hex\":\"abcdef00") != std::string::npos);
    CHECK(out.find("\"viewport\":[0.00,0.00,64.00,32.00]") != std::string::npos);
    CHECK(out.find("\"blend\":1") != std::string::npos && out.find("\"count\":2}") != std::string::npos);
    CHECK(out.find("\"heap\":\"carte\",\"from\":\"copie\",\"address\":\"20100\",\"hex\":\"abcdef00") != std::string::npos);
    size_t unknown = 0;
    for (size_t at = 0; (at = out.find("\"heap\":\"inconnu\",\"from\":\"illisible\"", at)) != std::string::npos; ++at) {
        ++unknown;
    }
    CHECK(unknown == 3);
    CHECK(out.find('\n') != out.size() - 1);  // plusieurs passes : : les deux premiers dessins comptés ensemble

    const size_t ps = out.find("\"ps\":\"") + 6;
    const std::string hash = out.substr(ps, 16);
    const std::wstring shader = folder + L"nier_fsr_shaders\\" + std::wstring(hash.begin(), hash.end()) + L".cso";
    CHECK(read_file(shader).size() == code->GetBufferSize());
    DeleteFileW(shader.c_str());
    DeleteFileW((folder + L"nier_fsr_passes_99.jsonl").c_str());
    return 0;
}
