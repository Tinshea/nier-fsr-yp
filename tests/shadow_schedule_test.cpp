// Tour de rôle des ombres lointaines : jamais deux images de suite sans redessiner une cascade, et la matrice lue est
// toujours celle du dernier dessin. Le jeu est simulé : un bloc par image, branché après les dessins.
#include "fsr/shadow_schedule.h"

#include <cstdio>

#define CHECK(condition)                                                    \
    if (!(condition)) {                                                     \
        std::printf("ligne %d : %s\n", __LINE__, #condition);               \
        return 1;                                                           \
    }

using namespace shadow_schedule;

namespace {

void make_block(float (&b)[kFloats], float shift) {
    for (float& value : b) value = 0;
    b[0] = 10, b[1] = 20, b[2] = 100, b[3] = 630;
    for (unsigned row = 6; row <= 22; row += 4) b[row * 4 + 3] = 1;
    for (unsigned c = 0; c < kCascades; ++c) {
        float* m = b + matrix(c);
        m[0] = m[5] = 0.1f / static_cast<float>(1 + c);
        m[10] = 0.001f;
        m[3] = shift;
        m[7] = -shift;
    }
}

}  // namespace

int main() {
    float block[kFloats], out[kFloats];
    make_block(block, 0);
    CHECK(is_block(block));
    block[matrix(2) + 12] = 0.5f;
    CHECK(!is_block(block));

    Schedule schedule;
    float drawn_with[kCascades] = {};  // déplacement de chaque cascade à son dernier dessin
    unsigned skipped[kCascades] = {};
    unsigned last = 0;
    float shift = 0;
    const auto frame = [&](bool wanted, bool cleared) {
        schedule.next_frame(wanted);
        const unsigned skip = schedule.skip();
        for (unsigned c = 0; c < kCascades; ++c) {
            if (!(skip & (1u << c)) || cleared) {
                schedule.on_drawn(c);
                drawn_with[c] = shift;
            } else {
                ++skipped[c];
            }
        }
        make_block(block, shift);
        const float* read = schedule.on_block(block, out) ? out : block;
        for (unsigned c = 0; c < kCascades; ++c) {
            if (read[matrix(c) + 3] != drawn_with[c] || read[matrix(c) + 7] != -drawn_with[c]) return false;
        }
        for (std::size_t i = 0; i < matrix(2); ++i) {
            if (read[i] != block[i]) return false;  // le reste du bloc est celui du jeu
        }
        const bool twice = (skip & last) != 0 && !cleared;
        last = cleared ? 0 : skip;
        return !twice;
    };

    for (int i = 0; i < 100; ++i) {
        shift += 0.001f;  // caméra lente
        CHECK(frame(true, false));
    }
    CHECK(skipped[0] == 0 && skipped[1] == 0 && skipped[2] >= 48 && skipped[3] >= 48);

    // Caméra rapide : tout est redessiné, sauf pendant l'image où elle démarre.
    const unsigned before = skipped[2] + skipped[3];
    for (int i = 0; i < 20; ++i) {
        shift += 0.1f;
        CHECK(frame(true, false));
    }
    CHECK(skipped[2] + skipped[3] <= before + 1);

    // Le jeu efface tout malgré nous : l'ombre est redessinée, avec les matrices du jeu.
    for (int i = 0; i < 20; ++i) {
        shift += 0.001f;
        CHECK(frame(true, i % 3 == 0));
    }

    // Option coupée : plus rien n'est sauté.
    const unsigned total = skipped[2] + skipped[3];
    for (int i = 0; i < 10; ++i) CHECK(frame(false, false));
    CHECK(skipped[2] + skipped[3] == total);

    // Images sans ombres (menu) puis retour : la première image les redessine.
    for (int i = 0; i < 4; ++i) CHECK(frame(true, false));
    schedule.next_frame(true);
    schedule.next_frame(true);
    CHECK(schedule.skip() == 0);
    std::printf("ombres : ok\n");
    return 0;
}
