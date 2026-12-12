// Sommets et tampons du jeu, pour retrouver la géométrie d'un dessin (capture/shadow_census, fsr/shadow_trim).
#pragma once

#include <d3d12.h>

#include <cstring>
#include <iterator>
#include <map>
#include <vector>

namespace capture::vertex_input {

constexpr UINT kSlots = 4;  // flux de sommets suivis

// Emplacement d'un élément de sommet.
struct Element {
    UINT slot = kSlots;  // kSlots : absent
    UINT offset = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};
struct Layout {
    Element position, joints, weights;
};

// Taille d'un élément de sommet, 0 si inconnue.
inline UINT format_size(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
            return 16;
        case DXGI_FORMAT_R32G32B32_FLOAT:
            return 12;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R32G32_FLOAT:
            return 8;
        case DXGI_FORMAT_R8G8B8A8_UINT:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_SNORM:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R16G16_FLOAT:
        case DXGI_FORMAT_R16G16_UNORM:
        case DXGI_FORMAT_R16G16_SNORM:
            return 4;
        default:
            return 0;
    }
}

inline Layout read_layout(const D3D12_INPUT_LAYOUT_DESC& desc) {
    constexpr UINT kAll = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
    Layout layout;
    UINT next[kAll] = {};
    bool lost[kAll] = {};  // un format inconnu avant : la place des éléments suivants n'est plus sûre
    for (UINT i = 0; i < desc.NumElements; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& e = desc.pInputElementDescs[i];
        if (e.InputSlot >= kAll) continue;
        const bool append = e.AlignedByteOffset == D3D12_APPEND_ALIGNED_ELEMENT;
        const bool placed = !append || !lost[e.InputSlot];
        const UINT offset = append ? next[e.InputSlot] : e.AlignedByteOffset;
        const UINT size = format_size(e.Format);
        next[e.InputSlot] = offset + size;
        lost[e.InputSlot] = !placed || size == 0;
        if (!placed || e.SemanticIndex != 0 || e.InputSlot >= kSlots ||
            e.InputSlotClass != D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA) {
            continue;
        }
        const Element element{e.InputSlot, offset, e.Format};
        if (_stricmp(e.SemanticName, "POSITION") == 0) {
            layout.position = element;
        } else if (_stricmp(e.SemanticName, "BLENDINDICES") == 0) {
            layout.joints = element;
        } else if (_stricmp(e.SemanticName, "BLENDWEIGHT") == 0) {
            layout.weights = element;
        }
    }
    return layout;
}

// Tampons du jeu par adresse. Comme capture/constants : les libérations sont inconnues, un nouveau tampon remplace
// tout ce qu'il recouvre. Pas de verrou ici.
class Buffers {
public:
    using Address = D3D12_GPU_VIRTUAL_ADDRESS;
    struct Buffer {
        Address begin;
        UINT64 size;
        ID3D12Resource* resource;  // sans référence : valable tant que le jeu s'en sert
        bool gpu_only;             // ni le processeur ni un shader ne peut y écrire : seules des copies le remplissent
    };

    // `replaced` reçoit le début des tampons recouverts. Les tampons de relecture ne sont pas suivis.
    void add(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc, std::vector<Address>* replaced = nullptr) {
        D3D12_HEAP_PROPERTIES heap{};
        if (FAILED(resource->GetHeapProperties(&heap, nullptr)) || heap.Type == D3D12_HEAP_TYPE_READBACK) return;
        const Address address = resource->GetGPUVirtualAddress();
        auto first = map_.lower_bound(address);
        if (first != map_.begin()) {
            const auto before = std::prev(first);
            if (before->first + before->second.size > address) first = before;
        }
        const auto last = map_.lower_bound(address + desc.Width);
        for (auto it = first; replaced && it != last; ++it) replaced->push_back(it->first);
        map_.erase(first, last);
        map_[address] = {address, desc.Width, resource,
                         heap.Type == D3D12_HEAP_TYPE_DEFAULT &&
                             !(desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)};
    }

    // Tampon qui contient ces octets, ou nul.
    const Buffer* find(Address address, UINT64 size = 1) const {
        auto found = map_.upper_bound(address);
        if (!address || found == map_.begin()) return nullptr;
        --found;
        return address + size <= found->first + found->second.size ? &found->second : nullptr;
    }

private:
    std::map<Address, Buffer> map_;
};

}  // namespace capture::vertex_input
