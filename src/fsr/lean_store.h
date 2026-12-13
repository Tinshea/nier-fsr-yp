// Mémoire de la carte pour les modèles allégés (fsr/mesh_weld) : quelques grands tampons à nous, partagés. Le jeu ne les
// connaît pas et rien n'est écrit dans les siens. L'appelant protège les appels par son verrou, sauf mention.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

namespace lean_store {

struct Place {
    int block = -1;  // -1 : rien
    UINT64 offset = 0, size = 0;
};

class Store {
public:
    UINT64 block_size = 32ull << 20;
    size_t block_count = 6;  // 192 Mo au plus
    static constexpr unsigned kRest = 64;  // images avant de réutiliser une place : la carte a fini de la lire

    // Une place libre, ou block = -1 : il faut alors un bloc de plus (make_block puis add_block), ou c'est plein.
    Place take(UINT64 size) {
        size = (size + 255) & ~255ull;
        for (size_t b = 0; b < blocks_.size(); ++b) {
            auto& free = blocks_[b].free;
            for (auto it = free.begin(); it != free.end(); ++it) {
                if (it->second < size) continue;
                const Place place{static_cast<int>(b), it->first, size};
                const UINT64 left = it->second - size;
                free.erase(it);
                if (left) free[place.offset + size] = left;
                used_ += size;
                return place;
            }
        }
        return {};
    }
    bool full() const { return blocks_.size() >= block_count; }
    // Reste-t-il de quoi essayer de nouveau ?
    bool room() const { return !full() || used_ + block_size * block_count / 24 <= block_size * block_count; }

    // Sans verrou : la création peut prendre plusieurs millisecondes.
    static Microsoft::WRL::ComPtr<ID3D12Resource> make_block(ID3D12Device* device, UINT64 size) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> out;
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                        IID_PPV_ARGS(&out));
        return out;
    }
    void add_block(Microsoft::WRL::ComPtr<ID3D12Resource> buffer) {
        blocks_.push_back({std::move(buffer), {{0, block_size}}});
    }

    ID3D12Resource* buffer(const Place& place) const { return blocks_[static_cast<size_t>(place.block)].buffer.Get(); }

    // La place n'est rendue que quelques images plus tard.
    void retire(const Place& place, unsigned frame) {
        if (place.block >= 0) retired_.push_back({place, frame});
    }
    void tick(unsigned frame) {
        size_t kept = 0;
        for (const Retired& r : retired_) {
            if (frame - r.frame < kRest) {
                retired_[kept++] = r;
            } else {
                give(r.place);
            }
        }
        retired_.resize(kept);
    }
    UINT64 used() const { return used_; }

private:
    struct Block {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        std::map<UINT64, UINT64> free;  // début -> taille
    };
    struct Retired {
        Place place;
        unsigned frame;
    };

    void give(const Place& place) {
        auto& free = blocks_[static_cast<size_t>(place.block)].free;
        used_ -= place.size;
        auto it = free.emplace(place.offset, place.size).first;
        if (const auto next = std::next(it); next != free.end() && it->first + it->second == next->first) {
            it->second += next->second;
            free.erase(next);
        }
        if (it != free.begin()) {
            const auto before = std::prev(it);
            if (before->first + before->second == it->first) {
                before->second += it->second;
                free.erase(it);
            }
        }
    }

    std::vector<Block> blocks_;
    std::vector<Retired> retired_;
    UINT64 used_ = 0;
};

}  // namespace lean_store
