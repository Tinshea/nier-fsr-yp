// Lecture du bloc caméra et reprojection, sans carte graphique.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "camera/camera.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

// Caméra du jeu : proche 0,1, champ relevé en jeu ; `x` déplace la caméra vers la droite.
camera::Block make_block(float x) {
    camera::Block block{};
    const float view[16] = {1, 0, 0, -x, 0, 1, 0, -2, 0, 0, 1, -5, 0, 0, 0, 1};
    const float projection[16] = {1.2064f, 0, 0, 0, 0, 2.1448f, 0, 0, 0, 0, -1.00001f, -0.1f, 0, 0, -1, 0};
    std::memcpy(block.view, view, sizeof(view));
    std::memcpy(block.projection, projection, sizeof(projection));
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += projection[4 * i + k] * view[4 * k + j];
            }
            block.view_projection[4 * i + j] = sum;
        }
    }
    return block;
}

}  // namespace

int main() {
    {
        camera::Motion motion;
        CHECK(!camera::recording_motion(motion));  // rien vu
        camera::submit(make_block(0));
        CHECK(camera::recording_motion(motion) && !motion.continuous);
        CHECK(std::fabs(motion.near_plane - 0.1f) < 1e-3f && motion.far_plane > 1000);
        CHECK(std::fabs(motion.fov_y - 2 * std::atan(1 / 2.1448f)) < 1e-4f);
        // Vue de make_block : caméra en (0, 2, 5), qui regarde vers -z.
        CHECK(motion.position[0] == 0 && motion.position[1] == 2 && motion.position[2] == 5);
        CHECK(motion.right[0] == 1 && motion.up[1] == 1 && motion.forward[2] == -1);
        camera::end_frame();
        camera::submit(make_block(0.5f));
        CHECK(camera::recording_motion(motion) && motion.continuous);
        camera::end_frame();
        camera::submit(make_block(50));  // saut : changement de plan
        CHECK(camera::recording_motion(motion) && !motion.continuous);
        // Deux présentations sans caméra : la suite du test repart de zéro.
        camera::end_frame();
        camera::end_frame();
        camera::end_frame();
    }
    const camera::Block still = make_block(0);
    camera::Block parsed;
    CHECK(camera::parse(&still, sizeof(still), parsed));
    CHECK(!camera::parse(&still, sizeof(still) - 4, parsed));

    // Un produit qui ne correspond pas (constantes voisines, périmées) est refusé.
    camera::Block wrong = still;
    wrong.view_projection[3] += 10;
    CHECK(!camera::parse(&wrong, sizeof(wrong), parsed));

    float transform[16];
    camera::submit(still);
    camera::end_frame();
    CHECK(!camera::frame_reprojection(transform));  // une seule image connue

    // La caméra avance de 0,5 vers la droite : un point fixe à 10 unités devant elle part vers la gauche,
    // donc il se trouvait plus à droite à l'image précédente.
    camera::submit(make_block(0.5f));
    camera::end_frame();
    CHECK(camera::frame_reprojection(transform));
    const float z = -1.00001f * -10 - 0.1f;
    const float point[4] = {0, 0, z / 10, 1};  // centre de l'écran, profondeur normalisée
    float clip[4] = {};
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 4; ++k) {
            clip[i] += transform[4 * i + k] * point[k];
        }
    }
    CHECK(std::fabs(clip[0] / clip[3] - 1.2064f * 0.5f / 10) < 1e-3f);
    CHECK(std::fabs(clip[1] / clip[3]) < 1e-3f);

    // Une image sans caméra rompt la continuité.
    camera::end_frame();
    CHECK(!camera::frame_reprojection(transform));
    camera::submit(still);
    camera::end_frame();
    CHECK(!camera::frame_reprojection(transform));
    return 0;
}
