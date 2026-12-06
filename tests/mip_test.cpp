// Décalage des mipmaps : quels samplers sont touchés, et le jeu peut toujours créer les siens.
#include <windows.h>

#include <d3d12.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>

#include "fsr/mip_bias.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    CHECK(std::fabs(mip_bias::for_widths(1280, 2560) + 2.0f) < 1e-4f);
    CHECK(std::fabs(mip_bias::for_widths(1706, 2560) + 1.5855f) < 1e-3f);
    CHECK(mip_bias::for_widths(2560, 2560) == 0);
    CHECK(std::fabs(mip_bias::for_ratio(1.0f) + 1.0f) < 1e-4f && std::fabs(mip_bias::for_ratio(2.0f) + 2.0f) < 1e-4f);
    CHECK(std::fabs(mip_bias::for_ratio(1.5f) + 1.585f) < 1e-3f && mip_bias::for_ratio(0.5f) == 0);

    constexpr auto kWrap = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    constexpr auto kClamp = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    float bias = 0;
    CHECK(!mip_bias::adjust(D3D12_FILTER_ANISOTROPIC, kWrap, kWrap, 100, bias));  // sans agrandissement
    mip_bias::set(-1.5f);
    CHECK(mip_bias::adjust(D3D12_FILTER_ANISOTROPIC, kWrap, kWrap, 100, bias) && bias == -1.5f);
    bias = 0;
    CHECK(!mip_bias::adjust(D3D12_FILTER_ANISOTROPIC, kClamp, kClamp, 100, bias) && bias == 0);
    CHECK(!mip_bias::adjust(D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR, kWrap, kWrap, 100, bias));
    CHECK(!mip_bias::adjust(D3D12_FILTER_MIN_MAG_MIP_POINT, kWrap, kWrap, 100, bias));
    CHECK(!mip_bias::adjust(D3D12_FILTER_ANISOTROPIC, kWrap, kWrap, 0, bias));

    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    mip_bias::install(device.Get());

    const D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))));
    D3D12_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_ANISOTROPIC;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = kWrap;
    sampler.MaxAnisotropy = 16;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    device->CreateSampler(&sampler, heap->GetCPUDescriptorHandleForHeapStart());
    CHECK(mip_bias::counts().samplers == 1 && sampler.MipLODBias == 0);  // la description du jeu est intacte

    D3D12_STATIC_SAMPLER_DESC fixed[2]{};
    fixed[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    fixed[0].AddressU = fixed[0].AddressV = fixed[0].AddressW = kWrap;
    fixed[0].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    fixed[0].MaxLOD = D3D12_FLOAT32_MAX;
    fixed[1] = fixed[0];
    fixed[1].AddressU = fixed[1].AddressV = kClamp;
    fixed[1].ShaderRegister = 1;
    const D3D12_ROOT_SIGNATURE_DESC root{0, nullptr, 2, fixed, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    ComPtr<ID3D12RootSignature> signature;
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&signature))));
    CHECK(mip_bias::counts().static_samplers == 1);
    return 0;
}
