#include "fsr/mip_bias.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "hooks/patch.h"
#include "hooks/slots.h"

namespace mip_bias {
namespace {

namespace slot = hooks::slot;

std::atomic<float> g_bias{0};
std::atomic<unsigned> g_samplers{0};
std::atomic<unsigned> g_static{0};
void (*g_observer)(const void*, const void*, size_t) = nullptr;

using CreateSamplerFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateRootFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const void*, SIZE_T, REFIID, void**);

void STDMETHODCALLTYPE create_sampler_hook(ID3D12Device* self, const D3D12_SAMPLER_DESC* desc,
                                           D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    const auto original = hooks::original_of<CreateSamplerFn>(self, slot::kDeviceCreateSampler);
    if (desc) {
        D3D12_SAMPLER_DESC changed = *desc;
        if (adjust(changed.Filter, changed.AddressU, changed.AddressV, changed.MaxLOD, changed.MipLODBias)) {
            ++g_samplers;
            original(self, &changed, handle);
            return;
        }
    }
    original(self, desc, handle);
}

// Réécrit la signature racine si elle contient des samplers fixes à décaler. Nul : rien à changer.
ID3DBlob* rewrite(const void* data, SIZE_T size, unsigned& changed) {
    ID3D12VersionedRootSignatureDeserializer* reader = nullptr;
    if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(data, size, IID_PPV_ARGS(&reader)))) {
        return nullptr;
    }
    ID3DBlob* blob = nullptr;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = *reader->GetUnconvertedRootSignatureDesc();
    const bool first = desc.Version == D3D_ROOT_SIGNATURE_VERSION_1_0;
    if (first || desc.Version == D3D_ROOT_SIGNATURE_VERSION_1_1) {
        const UINT count = first ? desc.Desc_1_0.NumStaticSamplers : desc.Desc_1_1.NumStaticSamplers;
        const D3D12_STATIC_SAMPLER_DESC* source =
            first ? desc.Desc_1_0.pStaticSamplers : desc.Desc_1_1.pStaticSamplers;
        std::vector<D3D12_STATIC_SAMPLER_DESC> samplers(source, source + count);
        for (D3D12_STATIC_SAMPLER_DESC& s : samplers) {
            changed += adjust(s.Filter, s.AddressU, s.AddressV, s.MaxLOD, s.MipLODBias) ? 1 : 0;
        }
        if (changed) {
            (first ? desc.Desc_1_0.pStaticSamplers : desc.Desc_1_1.pStaticSamplers) = samplers.data();
            if (FAILED(D3D12SerializeVersionedRootSignature(&desc, &blob, nullptr))) {
                blob = nullptr;
            }
        }
    }
    reader->Release();
    return blob;
}

HRESULT STDMETHODCALLTYPE create_root_hook(ID3D12Device* self, UINT node, const void* data, SIZE_T size, REFIID riid,
                                           void** signature) {
    const auto original = hooks::original_of<CreateRootFn>(self, slot::kDeviceCreateRootSignature);
    if (g_bias.load() != 0 && data) {
        unsigned changed = 0;
        if (ID3DBlob* blob = rewrite(data, size, changed)) {
            const HRESULT result =
                original(self, node, blob->GetBufferPointer(), blob->GetBufferSize(), riid, signature);
            blob->Release();
            if (SUCCEEDED(result)) {
                g_static += changed;
                // La disposition des paramètres est la même : la description du jeu convient.
                if (g_observer && signature && *signature) {
                    g_observer(*signature, data, size);
                }
                return result;
            }
        }
    }
    const HRESULT result = original(self, node, data, size, riid, signature);
    if (SUCCEEDED(result) && g_observer && signature && *signature) {
        g_observer(*signature, data, size);
    }
    return result;
}

}  // namespace

float for_widths(unsigned render_width, unsigned display_width) {
    if (!render_width || render_width >= display_width) {
        return 0;
    }
    return std::log2(static_cast<float>(render_width) / static_cast<float>(display_width)) - 1.0f;
}

float for_ratio(float ratio) { return ratio >= 1.0f ? -std::log2(ratio) - 1.0f : 0.0f; }

void set(float bias) { g_bias = bias; }

void set_root_observer(void (*observer)(const void*, const void*, size_t)) { g_observer = observer; }

void install(ID3D12Device* device) {
    hooks::patch_vtable(device, slot::kDeviceCreateSampler, reinterpret_cast<void*>(&create_sampler_hook));
    hooks::patch_vtable(device, slot::kDeviceCreateRootSignature, reinterpret_cast<void*>(&create_root_hook));
}

bool adjust(D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE u, D3D12_TEXTURE_ADDRESS_MODE v, float max_lod,
            float& lod_bias) {
    const float bias = g_bias.load();
    // Les textures des objets se répètent ; les images plein écran et les ombres sont bornées ou comparées.
    const bool filtered = filter == D3D12_FILTER_ANISOTROPIC || filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR ||
                          filter == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    if (bias == 0 || !filtered || u != D3D12_TEXTURE_ADDRESS_MODE_WRAP || v != D3D12_TEXTURE_ADDRESS_MODE_WRAP ||
        max_lod <= 0) {
        return false;
    }
    lod_bias = std::clamp(lod_bias + bias, -16.0f, 15.99f);
    return true;
}

Counts counts() { return {g_samplers.load(), g_static.load()}; }

}  // namespace mip_bias
