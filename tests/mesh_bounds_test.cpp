// Boîte d'un dessin vue de la lumière : indices, décalage, instances, os, et refus de tout ce qui manque.
#include "capture/mesh_bounds.h"

#include <cstdio>
#include <vector>

#define CHECK(condition)                                                    \
    if (!(condition)) {                                                     \
        std::printf("ligne %d : %s\n", __LINE__, #condition);               \
        return 1;                                                           \
    }

using namespace capture::mesh_bounds;

namespace {

struct Vertex {
    float p[3];
    unsigned char joints[4];
    unsigned char weights[4];
};

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
bool is(const Box& box, float x0, float x1, float y0, float y1, float z0, float z1) {
    return near(box.low[0], x0) && near(box.high[0], x1) && near(box.low[1], y0) && near(box.high[1], y1) &&
           near(box.low[2], z0) && near(box.high[2], z1);
}

}  // namespace

int main() {
    CHECK(near(half(0x3C00), 1) && near(half(0xC000), -2) && near(half(0x3800), 0.5f) && half(0) == 0);

    // Le sommet 0 est très loin : il ne compte que si un indice le désigne.
    const Vertex vertices[] = {{{1000, 1000, 1000}, {}, {}},
                               {{0, 0, 0}, {0, 1, 0, 0}, {255, 0, 0, 0}},
                               {{2, 0, 0}, {0, 1, 0, 0}, {0, 255, 0, 0}},
                               {{0, 4, 6}, {0, 1, 0, 0}, {255, 0, 0, 0}}};
    const uint16_t indices[] = {0, 1, 0xFFFF, 2};
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float light[16] = {0.5f, 0, 0, 1, 0, 2, 0, 0, 0, 0, 1, -1, 0, 0, 0, 1};
    Mesh mesh;
    mesh.position = {reinterpret_cast<const unsigned char*>(vertices), sizeof(vertices), sizeof(Vertex), 0,
                     DXGI_FORMAT_R32G32B32_FLOAT};
    mesh.joints = mesh.weights = mesh.position;
    mesh.joints.offset = 12;
    mesh.joints.format = DXGI_FORMAT_R8G8B8A8_UINT;
    mesh.weights.offset = 16;
    mesh.weights.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    mesh.indices = reinterpret_cast<const unsigned char*>(indices);
    mesh.index_bytes = sizeof(indices);
    mesh.count = 4;
    mesh.base = 1;
    mesh.matrices = identity;
    mesh.rows = 4;
    {
        Box exact, loose;
        CHECK(compute(mesh, light, exact, loose));
        CHECK(is(exact, 1, 2, 0, 8, -1, 5) && is(loose, 1, 2, 0, 8, -1, 5));
    }
    {
        // Tourné de 45 degrés : la boîte des coins est plus large que celle des sommets.
        const float c = std::sqrt(0.5f);
        const float turned[16] = {c, -c, 0, 0, c, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        Mesh m = mesh;
        m.matrices = turned;
        Box exact, loose;
        CHECK(compute(m, identity, exact, loose));
        CHECK(near(exact.high[1], 4 * c) && near(loose.high[1], 6 * c) && loose.low[0] <= exact.low[0]);
    }
    {
        // Deux instances, la seconde décalée de 10.
        float two[32];
        std::copy_n(identity, 16, two);
        std::copy_n(identity, 16, two + 16);
        two[16 + 3] = 10;
        Mesh m = mesh;
        m.kind = Kind::Instanced;
        m.instances = 2;
        m.matrices = two;
        m.rows = 8;
        Box exact, loose;
        CHECK(compute(m, identity, exact, loose) && is(exact, 0, 12, 0, 4, 0, 6) && is(loose, 0, 12, 0, 4, 0, 6));
        m.rows = 4;
        CHECK(!compute(m, identity, exact, loose));
    }
    {
        // Deux os : le second monte de 100 ; seul le sommet (2, 0, 0) le suit.
        const float bones[24] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 100, 0, 0, 1, 0};
        Mesh m = mesh;
        m.kind = Kind::Skinned;
        m.matrices = bones;
        m.rows = 6;
        Box exact, loose;
        CHECK(compute(m, identity, exact, loose) && is(exact, 0, 2, 0, 100, 0, 6) && loose.empty());
        m.rows = 3;
        CHECK(!compute(m, identity, exact, loose));
        m.rows = 6;
        m.weights.format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        CHECK(!compute(m, identity, exact, loose));
    }
    Box exact, loose;
    Mesh m = mesh;
    m.base = 2;  // dépasse la fin des sommets
    CHECK(!compute(m, identity, exact, loose));
    m = mesh;
    m.base = -2;  // avant le début
    CHECK(!compute(m, identity, exact, loose));
    m = mesh;
    m.count = 5;  // plus d'indices que lus
    CHECK(!compute(m, identity, exact, loose));
    m = mesh;
    m.position.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    CHECK(!compute(m, identity, exact, loose));
    m = mesh;
    m.matrices = nullptr;
    CHECK(!compute(m, identity, exact, loose));
    std::printf("ok\n");
    return 0;
}
