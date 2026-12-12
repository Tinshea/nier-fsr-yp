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
    {
        Box box;
        CHECK(model_box(mesh, box) && is(box, 0, 2, 0, 4, 0, 6));
        float world[16], moved[16];
        std::copy_n(identity, 16, world);
        std::copy_n(light, 16, moved);
        CHECK(!outside(box, world, identity, 0));
        world[3] = 1.2f;  // de 1,2 à 3,2 : dehors, sauf avec une marge de 0,3
        CHECK(outside(box, world, identity, 0.1f) && !outside(box, world, identity, 0.3f));
        world[3] = -2.5f;  // de -2,5 à -0,5 : à cheval sur le bord
        CHECK(!outside(box, world, identity, 0));
        world[3] = 0, world[7] = -5.2f;
        CHECK(outside(box, world, identity, 0.1f));
        world[7] = 0, world[11] = 50;  // seule la profondeur change : jamais dehors
        CHECK(!outside(box, world, identity, 0));
        // Même réponse que les huit coins calculés par compute().
        int out_count = 0;
        for (int i = 0; i < 400; ++i) {
            const float t = static_cast<float>(i), c = std::cos(t / 10), s = std::sin(t / 10);
            const float turned[16] = {c, -s, 0, 0.04f * t - 9, s, c, 0, 1 - t / 100, 0, 0, 1, 0, 0, 0, 0, 1};
            Mesh m = mesh;
            m.matrices = turned;
            Box exact, loose;
            CHECK(compute(m, light, exact, loose));
            const bool out =
                loose.low[0] > 1.05f || loose.high[0] < -1.05f || loose.low[1] > 1.05f || loose.high[1] < -1.05f;
            CHECK(outside(box, turned, light, 0.05f) == out);
            out_count += out;
        }
        CHECK(out_count > 50 && out_count < 350);
        moved[12] = 0.1f;  // perspective : refusé
        world[3] = 1000;
        CHECK(outside(box, world, light, 0) && !outside(box, world, moved, 0));
        world[3] = NAN;
        CHECK(!outside(box, world, light, 0));
    }
    {
        // Caméra en perspective, placée et tournée au hasard : jamais « dehors » pour une boîte dont un point est à
        // l'écran, et presque toujours « dehors » pour les autres.
        Box box;
        CHECK(model_box(mesh, box));
        unsigned seed = 1;
        const auto random = [&](float low, float high) {
            seed = seed * 1664525u + 1013904223u;
            return low + (high - low) * static_cast<float>(seed >> 8) / 16777216.0f;
        };
        int out_count = 0, seen_count = 0;
        for (int i = 0; i < 4000; ++i) {
            const float a = random(0, 6.28f), b = random(-1, 1), c = std::cos(a), s = std::sin(a), n = std::cos(b),
                        u = std::sin(b);
            const float world[16] = {c,  0, s, random(-40, 40), 0, 1, 0, random(-20, 20),
                                     -s, 0, c, random(-60, 20), 0, 0, 0, 1};
            const float view[16] = {1, 0, 0, 0, 0, n, -u, 0, 0, u, n, 0, 0, 0, 0, 1};
            const float projection[16] = {1, 0, 0, 0, 0, 1.8f, 0, 0, 0, 0, 0, 0.1f, 0, 0, -1, 0};
            float both[16] = {};
            for (int row = 0; row < 4; ++row) {
                for (int column = 0; column < 4; ++column) {
                    for (int k = 0; k < 4; ++k) both[row * 4 + column] += projection[row * 4 + k] * view[k * 4 + column];
                }
            }
            const bool out = outside_view(box, world, both, 0);
            bool seen = false;
            for (int k = 0; k < 1000; ++k) {  // points de la boîte, bords compris
                const int at[3] = {k % 10, k / 10 % 10, k / 100};
                float p[3], q[3], clip[4];
                for (int j = 0; j < 3; ++j) {
                    p[j] = box.low[j] + (box.high[j] - box.low[j]) * static_cast<float>(at[j]) / 9;
                }
                transform(world, p, q);
                for (int j = 0; j < 4; ++j) {
                    clip[j] = both[j * 4] * q[0] + both[j * 4 + 1] * q[1] + both[j * 4 + 2] * q[2] + both[j * 4 + 3];
                }
                seen = seen || (clip[3] > 0 && std::fabs(clip[0]) < clip[3] && std::fabs(clip[1]) < clip[3]);
            }
            CHECK(!(out && seen));
            CHECK(!outside_view(box, world, both, 0.05f) || out);  // la marge ne fait que garder plus
            out_count += out;
            seen_count += seen;
        }
        std::printf("caméra : %d dehors, %d visibles sur 4000\n", out_count, seen_count);
        CHECK(seen_count > 400 && out_count > 2000 && out_count + seen_count > 3600);
        const float zero[16] = {}, lost[16] = {NAN};
        CHECK(!outside_view(box, identity, zero, 0.05f) && !outside_view(box, identity, lost, 0.05f));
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
