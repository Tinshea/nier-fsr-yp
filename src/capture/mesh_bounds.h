// Boîte englobante d'un dessin, vue de la lumière (capture/shadow_census). Sans appel à D3D12, pour être testé seul
// (tests/mesh_bounds_test.cpp). Matrices rangées par lignes, vecteur colonne, comme dans les shaders du jeu.
#pragma once

#include <dxgiformat.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace capture::mesh_bounds {

struct Box {
    float low[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
    float high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    bool empty() const { return low[0] > high[0]; }
    void add(const float (&p)[3]) {
        for (int i = 0; i < 3; ++i) {
            low[i] = (std::min)(low[i], p[i]);
            high[i] = (std::max)(high[i], p[i]);
        }
    }
};

// Un flux de sommets : octets à partir du sommet 0, et place de l'élément voulu dans chaque sommet.
struct Stream {
    const unsigned char* data = nullptr;
    size_t size = 0;
    uint32_t stride = 0;
    uint32_t offset = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

enum class Kind { Static, Instanced, Skinned };

struct Mesh {
    Stream position, joints, weights;        // les deux derniers pour Skinned
    const unsigned char* indices = nullptr;  // nul : sommets dans l'ordre
    size_t index_bytes = 0;
    bool wide = false;  // indices de 32 bits
    uint32_t count = 0;
    int32_t base = 0;  // ajouté à chaque indice ; premier sommet sans indices
    Kind kind = Kind::Static;
    const float* matrices = nullptr;  // cb11 : 4 lignes par instance, ou 3 lignes par os
    size_t rows = 0;                  // nombre de lignes de 4 nombres
    uint32_t instances = 1;
};

inline float half(uint16_t h) {
    const int exponent = (h >> 10) & 31;
    const float mantissa = static_cast<float>(h & 1023) / 1024.0f;
    const float value = exponent == 0 ? std::ldexp(mantissa, -14) : std::ldexp(1.0f + mantissa, exponent - 15);
    return h & 0x8000 ? -value : value;
}

inline bool known_position(DXGI_FORMAT format) {
    return format == DXGI_FORMAT_R32G32B32_FLOAT || format == DXGI_FORMAT_R32G32B32A32_FLOAT ||
           format == DXGI_FORMAT_R16G16B16A16_FLOAT;
}

inline const unsigned char* element(const Stream& s, int64_t vertex, size_t bytes) {
    if (!s.data || vertex < 0) return nullptr;
    const uint64_t at = static_cast<uint64_t>(vertex) * s.stride + s.offset;
    return at + bytes <= s.size ? s.data + at : nullptr;
}

inline bool read_position(const Stream& s, int64_t vertex, float (&p)[3]) {
    if (s.format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        uint16_t h[3];
        const unsigned char* from = element(s, vertex, sizeof(h));
        if (!from) return false;
        std::memcpy(h, from, sizeof(h));
        for (int i = 0; i < 3; ++i) p[i] = half(h[i]);
        return true;
    }
    const unsigned char* from = element(s, vertex, sizeof(p));
    if (!from) return false;
    std::memcpy(p, from, sizeof(p));
    return true;
}

inline void transform(const float* rows, const float (&p)[3], float (&out)[3]) {
    for (int i = 0; i < 3; ++i) {
        const float* r = rows + i * 4;
        out[i] = r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + r[3];
    }
}

// Boîte du modèle : sommets désignés par les indices, sans matrice. Faux dans les mêmes cas que compute().
inline bool model_box(const Mesh& mesh, Box& box) {
    if (!known_position(mesh.position.format) || !mesh.indices || mesh.count == 0) return false;
    const size_t width = mesh.wide ? 4 : 2;
    if (static_cast<uint64_t>(mesh.count) * width > mesh.index_bytes) return false;
    for (uint32_t i = 0; i < mesh.count; ++i) {
        uint32_t index = 0;
        std::memcpy(&index, mesh.indices + i * width, width);
        if (index == (mesh.wide ? 0xFFFFFFFFu : 0xFFFFu)) continue;  // coupure de bande
        float p[3];
        if (!read_position(mesh.position, static_cast<int64_t>(index) + mesh.base, p)) return false;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
        box.add(p);
    }
    return !box.empty();
}

// Vrai si la boîte du modèle, placée par `world` puis `light`, est entièrement hors du carré [-1, 1] élargi de
// `margin`. Au moindre doute (perspective, nombre invalide), faux.
inline bool outside(const Box& box, const float (&world)[16], const float (&light)[16], float margin) {
    for (const float* last : {world + 12, light + 12}) {
        if (last[0] != 0 || last[1] != 0 || last[2] != 0 || last[3] != 1) return false;
    }
    const float limit = 1 + margin;
    bool out = false;
    for (int axis = 0; axis < 2; ++axis) {
        const float* l = light + axis * 4;
        float centre = l[3], reach = 0;
        for (int i = 0; i < 3; ++i) {
            const float m = l[0] * world[i] + l[1] * world[4 + i] + l[2] * world[8 + i];
            centre += l[i] * world[i * 4 + 3] + m * (box.low[i] + box.high[i]) / 2;
            reach += std::fabs(m) * (box.high[i] - box.low[i]) / 2;
        }
        if (!std::isfinite(centre) || !std::isfinite(reach)) return false;
        out = out || centre - reach > limit || centre + reach < -limit;
    }
    return out;
}

// Même question pour une caméra : vrai si la boîte du modèle est entièrement au-delà d'un même bord de l'image, élargie
// de `margin`, ou derrière la caméra. `view_projection` : monde -> position à l'écran avant division. Le proche et le
// lointain ne sont pas regardés. Au moindre doute (nombre invalide), faux.
inline bool outside_view(const Box& box, const float (&world)[16], const float (&view_projection)[16], float margin) {
    float centre[4] = {}, slope[4][3] = {};  // x, y et w de la position, linéaires dans la boîte
    for (const int row : {0, 1, 3}) {
        const float* v = view_projection + row * 4;
        centre[row] = v[0] * world[3] + v[1] * world[7] + v[2] * world[11] + v[3] * world[15];
        for (int i = 0; i < 3; ++i) {
            const float m = v[0] * world[i] + v[1] * world[4 + i] + v[2] * world[8 + i] + v[3] * world[12 + i];
            centre[row] += m * (box.low[i] + box.high[i]) / 2;
            slope[row][i] = m * (box.high[i] - box.low[i]) / 2;
        }
    }
    // Plus petite valeur dans la boîte de `sign` x ligne - `scale` x w : positive, tout est au-delà de ce bord.
    const auto least = [&](int row, float sign, float scale) {
        float value = sign * centre[row] - scale * centre[3];
        for (int i = 0; i < 3; ++i) value -= std::fabs(sign * slope[row][i] - scale * slope[3][i]);
        return value;
    };
    bool out = least(3, 0, 1) > 0;  // w négatif partout : derrière
    for (const int row : {0, 1}) {
        for (const float sign : {1.0f, -1.0f}) {
            const float value = least(row, sign, 1 + margin);
            if (!std::isfinite(value)) return false;
            out = out || value > 0;
        }
    }
    return out;
}

// `light` : matrice monde -> cascade (4 lignes, sans perspective). `exact` : chaque sommet transformé. `loose` : les
// huit coins de la boîte du modèle, ce qu'un tri rapide utiliserait (vide pour Skinned).
// Faux si un sommet, un indice ou une matrice manque, ou si un format est inconnu.
inline bool compute(const Mesh& mesh, const float (&light)[16], Box& exact, Box& loose) {
    if (!known_position(mesh.position.format) || !mesh.matrices || mesh.count == 0 || mesh.instances == 0) return false;
    const size_t width = mesh.wide ? 4 : 2;
    if (mesh.indices && static_cast<uint64_t>(mesh.count) * width > mesh.index_bytes) return false;
    const bool skinned = mesh.kind == Kind::Skinned;
    if (skinned &&
        (mesh.joints.format != DXGI_FORMAT_R8G8B8A8_UINT || mesh.weights.format != DXGI_FORMAT_R8G8B8A8_UNORM)) {
        return false;
    }
    const uint32_t copies = mesh.kind == Kind::Instanced ? mesh.instances : 1;
    if (!skinned && mesh.rows < static_cast<size_t>(copies) * 4) return false;
    Box model;
    for (uint32_t i = 0; i < mesh.count; ++i) {
        int64_t vertex = i;
        if (mesh.indices) {
            uint32_t index = 0;
            std::memcpy(&index, mesh.indices + i * width, width);
            if (index == (mesh.wide ? 0xFFFFFFFFu : 0xFFFFu)) continue;  // coupure de bande
            vertex = index;
        }
        vertex += mesh.base;
        float p[3];
        if (!read_position(mesh.position, vertex, p)) return false;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
        model.add(p);
        if (!skinned) {
            for (uint32_t c = 0; c < copies; ++c) {
                float world[3], seen[3];
                transform(mesh.matrices + c * 16, p, world);
                transform(light, world, seen);
                exact.add(seen);
            }
            continue;
        }
        const unsigned char* joints = element(mesh.joints, vertex, 4);
        const unsigned char* weights = element(mesh.weights, vertex, 4);
        if (!joints || !weights) return false;
        float blend[12] = {};
        for (int j = 0; j < 4; ++j) {
            if (weights[j] == 0) continue;
            const size_t row = static_cast<size_t>(joints[j]) * 3;
            if (row + 3 > mesh.rows) return false;
            const float weight = static_cast<float>(weights[j]) / 255.0f;
            for (int k = 0; k < 12; ++k) blend[k] += mesh.matrices[row * 4 + k] * weight;
        }
        float world[3], seen[3];
        transform(blend, p, world);
        transform(light, world, seen);
        exact.add(seen);
    }
    if (exact.empty()) return false;
    for (uint32_t c = 0; !skinned && c < copies; ++c) {
        for (int corner = 0; corner < 8; ++corner) {
            const float p[3] = {corner & 1 ? model.high[0] : model.low[0], corner & 2 ? model.high[1] : model.low[1],
                                corner & 4 ? model.high[2] : model.low[2]};
            float world[3], seen[3];
            transform(mesh.matrices + c * 16, p, world);
            transform(light, world, seen);
            loose.add(seen);
        }
    }
    return true;
}

}  // namespace capture::mesh_bounds
