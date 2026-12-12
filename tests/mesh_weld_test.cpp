// Les modèles allégés (fsr/mesh_weld.h) : les mêmes triangles, coins dans le même sens, et moins de sommets calculés.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "fsr/mesh_weld.h"

#define CHECK(condition)                                      \
    if (!(condition)) {                                       \
        std::printf("ligne %d : %s\n", __LINE__, #condition); \
        return 1;                                             \
    }

namespace {

using Point = std::array<float, 3>;
using Triangle = std::array<Point, 3>;

// Un triangle commence par n'importe lequel de ses coins : le plus petit d'abord, sens gardé.
Triangle turned(Triangle t) {
    std::rotate(t.begin(), std::min_element(t.begin(), t.end()), t.end());
    return t;
}

struct Vertex {
    Point position;
    float other[4];  // normale, texture : ce qui sépare deux sommets de même position
};

}  // namespace

int main() {
    std::mt19937 random(7);
    double before = 0, after = 0;
    for (int round = 0; round < 60; ++round) {
        // Une grille bosselée, chaque triangle avec ses propres sommets, dans le désordre ; quelques triangles plats.
        const int side = 2 + static_cast<int>(random() % 40);
        const auto point = [&](int x, int y) {
            return Point{static_cast<float>(x), static_cast<float>(y), static_cast<float>((x * 7 + y * 13) % 5)};
        };
        std::vector<std::array<Point, 3>> source;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                source.push_back({point(x, y), point(x + 1, y), point(x, y + 1)});
                source.push_back({point(x + 1, y), point(x + 1, y + 1), point(x, y + 1)});
            }
        }
        std::shuffle(source.begin(), source.end(), random);
        const size_t solid = source.size();
        source.insert(source.begin() + static_cast<ptrdiff_t>(solid / 2), {point(0, 0), point(0, 0), point(1, 1)});
        std::vector<Vertex> vertices(11);  // onze sommets avant le premier : décalage du dessin
        std::vector<uint32_t> indices;
        for (const auto& t : source) {
            for (const Point& p : t) {
                indices.push_back(static_cast<uint32_t>(vertices.size() - 11));
                vertices.push_back({p, {static_cast<float>(indices.size())}});
            }
        }
        const bool wide = round % 2 == 0;
        std::vector<uint16_t> narrow;
        for (const uint32_t v : indices) narrow.push_back(static_cast<uint16_t>(v));
        capture::mesh_bounds::Mesh mesh;
        mesh.position = {reinterpret_cast<const unsigned char*>(vertices.data()), vertices.size() * sizeof(Vertex),
                         sizeof(Vertex), 0, DXGI_FORMAT_R32G32B32_FLOAT};
        mesh.indices = wide ? reinterpret_cast<const unsigned char*>(indices.data())
                            : reinterpret_cast<const unsigned char*>(narrow.data());
        mesh.wide = wide;
        mesh.index_bytes = indices.size() * (wide ? 4 : 2);
        mesh.count = static_cast<uint32_t>(indices.size());
        mesh.base = 11;
        mesh_weld::Result lean;
        CHECK(mesh_weld::build(mesh, lean));
        CHECK(lean.indices.size() == solid * 3);
        CHECK(lean.positions.size() == static_cast<size_t>((side + 1) * (side + 1)));
        std::vector<Triangle> wanted, got;
        for (const auto& t : source) {
            if (t[0] != t[1]) wanted.push_back(turned(t));
        }
        for (size_t i = 0; i < lean.indices.size(); i += 3) {
            Triangle t;
            for (size_t k = 0; k < 3; ++k) {
                CHECK(lean.indices[i + k] < lean.positions.size());
                t[k] = lean.positions[lean.indices[i + k]];
            }
            got.push_back(turned(t));
        }
        std::sort(wanted.begin(), wanted.end());
        std::sort(got.begin(), got.end());
        CHECK(wanted == got);
        before += static_cast<double>(mesh_weld::vertex_work(indices)) / static_cast<double>(solid);
        after += static_cast<double>(mesh_weld::vertex_work(lean.indices)) / static_cast<double>(solid);

        // Refus : un indice hors des sommets, un nombre d'indices qui n'est pas une liste de triangles, un autre format.
        capture::mesh_bounds::Mesh bad = mesh;
        bad.base = 12;
        CHECK(!mesh_weld::build(bad, lean));
        bad = mesh;
        bad.count -= 1;
        CHECK(!mesh_weld::build(bad, lean));
        bad = mesh;
        bad.position.format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        CHECK(!mesh_weld::build(bad, lean));
        bad = mesh;
        bad.index_bytes -= 1;
        CHECK(!mesh_weld::build(bad, lean));
    }
    std::printf("sommets par triangle : %.2f avant, %.2f après\n", before / 60, after / 60);
    CHECK(after / 60 < 0.9 && before / 60 > 2.9);
    return 0;
}
