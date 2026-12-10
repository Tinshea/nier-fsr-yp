// Retouche de pixel shader : une vraie compilation HLSL, retouchée, doit rester un shader valide dont les
// lectures utilisent les UV mis à l'échelle, et dont l'empreinte DXBC est celle que calcule Direct3D.
#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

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

int main(int argc, char** argv) {
    constexpr char kShader[] =
        "Texture2D t : register(t0); SamplerState s : register(s0);\n"
        "float4 main(float4 p : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  float4 a = t.Sample(s, uv);\n"
        "  float4 b = t.Sample(s, uv + float2(0.01, 0));\n"
        "  return a + b + float4(uv * 2 - 1, 0, 0);\n"
        "}\n";
    ComPtr<ID3DBlob> code, errors;
    CHECK(SUCCEEDED(D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &code,
                               &errors)));
    const auto* original = static_cast<const uint8_t*>(code->GetBufferPointer());
    // Sans modification de contenu, l'empreinte recalculée est celle du compilateur.
    uint8_t sum[16];
    patch::container_checksum(original, code->GetBufferSize(), sum);
    CHECK(std::memcmp(sum, original + 4, 16) == 0);

    std::vector<uint8_t> out;
    unsigned changed = 0;
    CHECK(patch::scale_input_uv(original, code->GetBufferSize(), 0.5f, {}, out, &changed));
    CHECK(changed >= 3);
    patch::container_checksum(out.data(), out.size(), sum);
    CHECK(std::memcmp(sum, out.data() + 4, 16) == 0);
    ComPtr<ID3DBlob> text;
    CHECK(SUCCEEDED(D3DDisassemble(out.data(), out.size(), 0, nullptr, &text)));
    const std::string listing(static_cast<const char*>(text->GetBufferPointer()), text->GetBufferSize());
    std::printf("%s\n", listing.c_str());
    CHECK(listing.find("mul r") != std::string::npos && listing.find("v1.xyxx, l(0.500000, 0.500000") != std::string::npos);
    CHECK(listing.find("dcl_temps") != std::string::npos);

    // La taille lue par resinfo est réduite.
    constexpr char kSized[] =
        "Texture2D<float> z : register(t13);\n"
        "float4 main(float4 p : SV_Position) : SV_Target {\n"
        "  float2 size; z.GetDimensions(size.x, size.y);\n"
        "  return z.Load(int3(size * p.xy / 512, 0));\n"
        "}\n";
    ComPtr<ID3DBlob> sized, sized_text;
    CHECK(SUCCEEDED(D3DCompile(kSized, sizeof(kSized) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &sized,
                               &errors)));
    std::vector<uint8_t> shrunk;
    CHECK(patch::scale_size_query(sized->GetBufferPointer(), sized->GetBufferSize(), 0.5f, shrunk));
    patch::container_checksum(shrunk.data(), shrunk.size(), sum);
    CHECK(std::memcmp(sum, shrunk.data() + 4, 16) == 0);
    CHECK(SUCCEEDED(D3DDisassemble(shrunk.data(), shrunk.size(), 0, nullptr, &sized_text)));
    CHECK(std::string(static_cast<const char*>(sized_text->GetBufferPointer())).find("l(0.500000, 0.500000, 0") !=
          std::string::npos);
    CHECK(!patch::scale_size_query(original, code->GetBufferSize(), 0.5f, shrunk));  // no resinfo here

    // Les nouveaux octets sont acceptés par Direct3D 12 comme pixel shader.
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC root{1, &parameter, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    constexpr char kVertex[] = "float4 main(uint i : SV_VertexID, out float2 uv : TEXCOORD0) : SV_Position {"
                               " uv = float2((i << 1) & 2, i & 2); return float4(uv * 2 - 1, 0, 1); }";
    ComPtr<ID3DBlob> vertex;
    CHECK(SUCCEEDED(D3DCompile(kVertex, sizeof(kVertex) - 1, nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vertex,
                               &errors)));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
    state.pRootSignature = signature.Get();
    state.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
    state.PS = {out.data(), out.size()};
    state.RasterizerState = {D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, 0,
                             D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF};
    state.SampleMask = 0xFFFFFFFF;
    state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    state.NumRenderTargets = 1;
    state.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    state.SampleDesc.Count = 1;
    state.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D12PipelineState> pipeline;
    CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&pipeline))));

    // Vertex shader du masque d'ombres : précompilé dans les deux formats pour les ratios prévus, refusé pour les autres.
    std::vector<uint8_t> shadow;
    for (const float ratio : {1.5f, 1.7f, 2.0f, 3.0f}) {
        for (const bool dxil : {true, false}) {
            CHECK(patch::compile_shadow_mask_vertex(ratio, dxil, shadow));
            CHECK(shadow.size() > 100 && std::memcmp(shadow.data(), "DXBC", 4) == 0);
            CHECK((std::search(shadow.begin(), shadow.end(), "DXIL", "DXIL" + 4) != shadow.end()) == dxil);
        }
    }
    CHECK(!patch::compile_shadow_mask_vertex(2.5f, true, shadow));
    CHECK(!patch::compile_shadow_mask_vertex(2.5f, false, shadow));

    // Refus propres : pas du DXBC, ou rien à retoucher.
    CHECK(!patch::scale_input_uv("pas un shader", 13, 0.5f, {}, out));
    CHECK(!patch::scale_input_uv(original, 20, 0.5f, {}, out));

    // Optionnel : l'occlusion ambiante du jeu (un seul argument : son chemin), écrite en <chemin>.fit pour relecture.
    if (argc == 2) {
        std::ifstream game(argv[1], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        const uint64_t print = patch::fingerprint(source.data(), source.size());
        CHECK(print == 0xa6a0b6a1647b4269ull || print == 0xe82de664a3f059a0ull);
        CHECK(patch::scale_input_uv(source.data(), source.size(), 0.5f, {}, out, &changed, true));
        std::ofstream(std::string(argv[1]) + ".fit", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        std::printf("occlusion ambiante : %u lectures de l'écran, %zu octets\n", changed, out.size());
    }
    // Optionnel : la vitesse des objets du jeu (chemin, puis le mot « vitesse »), écrite en <chemin>.vel pour relecture.
    if (argc == 3 && std::string(argv[2]) == "vitesse") {
        std::ifstream game(argv[1], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        CHECK(patch::fingerprint(source.data(), source.size()) == 0xa4f4147be50789eeull);
        CHECK(patch::signed_object_velocity(source.data(), source.size(), out));
        CHECK(out.size() == source.size());
        std::ofstream(std::string(argv[1]) + ".vel", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        CHECK(!patch::signed_object_velocity(out.data(), out.size(), out));  // déjà retouché : plus rien à faire
        std::printf("vitesse des objets : retouchée, %zu octets\n", source.size());
    }
    // Optionnel : les deux passes de brouillard de la ville inondée (chemin, puis « brouillard »), écrites en .fog.
    if (argc == 3 && std::string(argv[2]) == "brouillard") {
        std::ifstream game(argv[1], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        const uint64_t print = patch::fingerprint(source.data(), source.size());
        CHECK(print == 0xe3b458cb91dbbcb6ull || print == 0xa90eb2374a204276ull);
        if (print == 0xe3b458cb91dbbcb6ull) {
            CHECK(patch::scale_input_uv(source.data(), source.size(), 0.5f, {0, 2, 10}, out, &changed));
            CHECK(changed == 1);  // only the picture under the fog
        } else {
            CHECK(patch::scale_size_query(source.data(), source.size(), 0.5f, out));
        }
        std::ofstream(std::string(argv[1]) + ".fog", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        std::printf("brouillard : retouche faite, %zu octets\n", out.size());
    }
    // Optionnel : la brume éclairée de la Cité engloutie (chemin, puis « brume »), écrite en .mist pour relecture.
    if (argc == 3 && std::string(argv[2]) == "brume") {
        std::ifstream game(argv[1], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        CHECK(patch::fingerprint(source.data(), source.size()) == 0x9de3139f2f3c4f15ull);
        CHECK(!patch::scale_mul_result(source.data(), source.size(), 19, 0.5f, out));  // pas une multiplication utile
        CHECK(patch::scale_mul_result(source.data(), source.size(), 20, 0.5f, out));
        std::ofstream(std::string(argv[1]) + ".mist", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        std::printf("brume : retouche faite, %zu octets\n", out.size());
    }
    // Optionnel : la vitesse de la caméra et le flou de mouvement du jeu (chemin, puis « camera » ou « flou »).
    if (argc == 3 && (std::string(argv[2]) == "camera" || std::string(argv[2]) == "flou")) {
        const bool camera = std::string(argv[2]) == "camera";
        std::ifstream game(argv[1], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        CHECK(patch::fingerprint(source.data(), source.size()) == (camera ? 0x4f81d3c6a6ea2faeull : 0x4b724da853e48ecfull));
        CHECK((camera ? patch::neutral_camera_velocity(source.data(), source.size(), out)
                      : patch::disable_motion_blur(source.data(), source.size(), out)));
        CHECK(out.size() == source.size());
        if (!camera) {
            // Le flou doit aussi pouvoir être retouché pour la zone réduite, tel quel et une fois neutralisé.
            std::vector<uint8_t> scaled;
            unsigned reads = 0;
            CHECK(patch::scale_input_uv(source.data(), source.size(), 1.0f / 1.5f, {}, scaled, &reads));
            std::printf("flou de mouvement d'origine : %u lectures\n", reads);
            CHECK(patch::scale_input_uv(out.data(), out.size(), 1.0f / 1.5f, {}, scaled, &reads));
            std::printf("flou de mouvement neutralisé : %u lectures\n", reads);
        }
        std::ofstream(std::string(argv[1]) + ".p4", std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        std::printf("%s : retouché, %zu octets\n", camera ? "vitesse de la caméra" : "flou de mouvement", source.size());
    }
    // Optionnel : le vrai flou du jeu (chemin en argument) doit donner exactement la sortie de l'outil Python.
    if (argc == 4) {
        std::ifstream game(argv[1], std::ios::binary), reference(argv[2], std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(game)), std::istreambuf_iterator<char>());
        const std::string expected((std::istreambuf_iterator<char>(reference)), std::istreambuf_iterator<char>());
        CHECK(!source.empty() && !expected.empty());
        CHECK(patch::fingerprint(source.data(), source.size()) == 0xc33cefcf549abb2eull);
        CHECK(patch::scale_input_uv(source.data(), source.size(), static_cast<float>(std::atof(argv[3])), {3}, out,
                                    &changed));
        CHECK(changed == 4 && out.size() == expected.size() && std::memcmp(out.data(), expected.data(), out.size()) == 0);
        std::printf("flou du jeu : identique à l'outil Python\n");
    }
    return 0;
}
