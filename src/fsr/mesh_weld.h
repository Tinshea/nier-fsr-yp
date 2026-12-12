// Version allégée d'un modèle, pour les dessins qui ne lisent que la position (ombres, pré-passe de profondeur) :
// sommets de même position fondus en un seul, triangles rangés pour que la carte réutilise les sommets déjà calculés
// (notes/bench/b4.md, « The game's models waste vertex work »). Mêmes triangles, mêmes coins, dans un autre ordre.
// Rangement : « Fast Triangle Reordering for Vertex Locality », Sander, Nehab et Barczak, 2007.
// Sans appel à D3D12, testé seul (tests/mesh_weld_test.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "capture/mesh_bounds.h"

namespace mesh_weld {

struct Result {
    std::vector<std::array<float, 3>> positions;  // dans l'ordre où les triangles les demandent
    std::vector<uint32_t> indices;                // liste de triangles
};

constexpr int kCache = 30;  // sommets récents que la carte réutilise

struct PositionHash {
    size_t operator()(const std::array<uint32_t, 3>& p) const {
        uint64_t h = (static_cast<uint64_t>(p[0]) << 32 | p[1]) * 0x9E3779B97F4A7C15ull;
        h = (h ^ (h >> 29) ^ p[2]) * 0xBF58476D1CE4E5B9ull;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

// Range les triangles ; les sommets sont numérotés de 0 à `vertices` - 1.
inline std::vector<uint32_t> reorder(const std::vector<uint32_t>& indices, uint32_t vertices) {
    const size_t triangles = indices.size() / 3;
    std::vector<uint32_t> live(vertices), start(static_cast<size_t>(vertices) + 1), users(indices.size());
    for (const uint32_t v : indices) ++live[v];
    for (uint32_t v = 0; v < vertices; ++v) start[v + 1] = start[v] + live[v];
    {
        std::vector<uint32_t> next(start.begin(), start.end() - 1);
        for (size_t i = 0; i < indices.size(); ++i) users[next[indices[i]]++] = static_cast<uint32_t>(i / 3);
    }
    std::vector<int64_t> stamp(vertices, -kCache - 1);
    std::vector<bool> done(triangles);
    std::vector<uint32_t> recent, ring, out;
    out.reserve(indices.size());
    int64_t time = 0;
    uint32_t cursor = 0;
    constexpr uint32_t kNone = UINT32_MAX;
    uint32_t fan = vertices ? 0 : kNone;
    while (fan != kNone) {
        ring.clear();
        for (uint32_t u = start[fan]; u < start[fan + 1]; ++u) {
            const uint32_t triangle = users[u];
            if (done[triangle]) continue;
            done[triangle] = true;
            for (size_t k = 0; k < 3; ++k) {
                const uint32_t v = indices[static_cast<size_t>(triangle) * 3 + k];
                out.push_back(v);
                recent.push_back(v);
                ring.push_back(v);
                --live[v];
                if (time - stamp[v] > kCache) stamp[v] = time++;
            }
        }
        // Le prochain : celui qui restera dans le cache pendant que ses triangles sont dessinés, le plus ancien d'abord.
        fan = kNone;
        int64_t best = -1;
        for (const uint32_t v : ring) {
            if (!live[v]) continue;
            const int64_t age = time - stamp[v];
            const int64_t priority = age + 2 * static_cast<int64_t>(live[v]) <= kCache ? age : 0;
            if (priority > best) {
                best = priority;
                fan = v;
            }
        }
        while (fan == kNone && !recent.empty()) {
            if (live[recent.back()]) fan = recent.back();
            recent.pop_back();
        }
        for (; fan == kNone && cursor < vertices; ++cursor) {
            if (live[cursor]) fan = cursor;
        }
    }
    return out;
}

// Liste de triangles seulement. Faux au moindre doute : le modèle est alors dessiné comme d'habitude.
inline bool build(const capture::mesh_bounds::Mesh& mesh, Result& out) {
    using namespace capture::mesh_bounds;
    const size_t width = mesh.wide ? 4 : 2;
    if (mesh.position.format != DXGI_FORMAT_R32G32B32_FLOAT || !mesh.indices || mesh.count == 0 || mesh.count % 3 ||
        static_cast<uint64_t>(mesh.count) * width > mesh.index_bytes) {
        return false;
    }
    std::unordered_map<std::array<uint32_t, 3>, uint32_t, PositionHash> places;
    places.reserve(mesh.count / 2);
    std::vector<std::array<float, 3>> positions;
    std::vector<uint32_t> indices;
    indices.reserve(mesh.count);
    for (uint32_t i = 0; i < mesh.count; i += 3) {
        uint32_t corners[3];
        for (uint32_t k = 0; k < 3; ++k) {
            uint32_t index = 0;
            std::memcpy(&index, mesh.indices + (i + k) * width, width);
            float p[3];
            if (!read_position(mesh.position, static_cast<int64_t>(index) + mesh.base, p)) return false;
            std::array<uint32_t, 3> bits;
            std::memcpy(bits.data(), p, sizeof(p));
            const auto [place, added] = places.try_emplace(bits, static_cast<uint32_t>(positions.size()));
            if (added) positions.push_back({p[0], p[1], p[2]});
            corners[k] = place->second;
        }
        // Deux coins confondus : le triangle n'a pas de surface, il ne dessine rien.
        if (corners[0] == corners[1] || corners[1] == corners[2] || corners[0] == corners[2]) continue;
        indices.insert(indices.end(), corners, corners + 3);
    }
    if (indices.empty()) return false;
    out.indices = reorder(indices, static_cast<uint32_t>(positions.size()));
    if (out.indices.size() != indices.size()) return false;
    std::vector<uint32_t> renamed(positions.size(), UINT32_MAX);
    out.positions.clear();
    for (uint32_t& v : out.indices) {
        if (renamed[v] == UINT32_MAX) {
            renamed[v] = static_cast<uint32_t>(out.positions.size());
            out.positions.push_back(positions[v]);
        }
        v = renamed[v];
    }
    return true;
}

// Sommets calculés par la carte pour ces indices, avec un cache simple.
inline size_t vertex_work(const std::vector<uint32_t>& indices) {
    std::unordered_map<uint32_t, size_t> entered;
    size_t count = 0;
    for (const uint32_t v : indices) {
        const auto [found, added] = entered.try_emplace(v, count);
        if (added || count - found->second >= static_cast<size_t>(kCache)) {
            found->second = count;
            ++count;
        }
    }
    return count;
}

}  // namespace mesh_weld
