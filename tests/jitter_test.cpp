// Suite de décalages et application aux viewports, sans carte graphique.
#include <cmath>
#include <cstdio>

#include "fsr/jitter.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

bool near_to(float a, float b) { return std::fabs(a - b) < 1e-4f; }

}  // namespace

int main() {
    // Halton (2, 3) centré : premiers termes connus, période de 8.
    CHECK(near_to(jitter::sequence(0).x, 0.0f) && near_to(jitter::sequence(0).y, 1.0f / 3 - 0.5f));
    CHECK(near_to(jitter::sequence(1).x, -0.25f) && near_to(jitter::sequence(1).y, 2.0f / 3 - 0.5f));
    CHECK(near_to(jitter::sequence(9).x, jitter::sequence(1).x));

    const int list = 0;
    const D3D12_VIEWPORT game{0, 0, 2560, 1440, 0, 1};
    D3D12_VIEWPORT out[16] = {};

    // Coupé : rien ne change.
    jitter::on_viewports(&list, 1, &game, out);
    CHECK(near_to(out[0].TopLeftX, 0));
    CHECK(jitter::on_targets(&list, true, out) == 0);

    jitter::set_enabled(true);
    // Début d'image : le viewport déjà actif est redéfini avec le décalage.
    CHECK(jitter::on_targets(&list, true, out) == 1);
    const jitter::Offset first = jitter::current(&list);
    CHECK(near_to(out[0].TopLeftX, first.x) && near_to(out[0].TopLeftY, first.y));
    CHECK(near_to(out[0].Width, 2560));

    // Passe hors scène sans nouveau viewport : le décalage est retiré.
    CHECK(jitter::on_targets(&list, false, out) == 1);
    CHECK(near_to(out[0].TopLeftX, 0) && near_to(out[0].TopLeftY, 0));
    const D3D12_VIEWPORT shadow{4096, 0, 4096, 4096, 0, 1};
    jitter::on_viewports(&list, 1, &shadow, out);
    CHECK(near_to(out[0].TopLeftX, 4096));

    // Retour dans la scène de la même image : même décalage.
    jitter::on_viewports(&list, 1, &game, out);
    CHECK(jitter::on_targets(&list, true, out) == 1);
    CHECK(near_to(out[0].TopLeftX, first.x));
    jitter::on_viewports(&list, 1, &game, out);
    CHECK(near_to(out[0].TopLeftY, first.y));

    // La scène est copiée puis relue : le dessin qui suit n'est pas décalé, même si le viewport est redéfini.
    CHECK(jitter::on_scene_copied(&list, out) == 1);
    CHECK(near_to(out[0].TopLeftX, 0) && near_to(out[0].TopLeftY, 0));
    jitter::on_viewports(&list, 1, &game, out);
    CHECK(near_to(out[0].TopLeftX, 0));
    CHECK(jitter::on_scene_copied(&list, out) == 0);
    // Les cibles de la scène sont rebranchées : même décalage qu'avant.
    CHECK(jitter::on_targets(&list, true, out) == 1);
    CHECK(near_to(out[0].TopLeftX, first.x) && near_to(out[0].TopLeftY, first.y));

    // Seconde pré-passe de la même image, dans la même command list puis dans une autre : même décalage.
    // (Le jeu en fait deux ; avec deux décalages, le personnage sortait noir.)
    CHECK(jitter::on_targets(&list, true, out) == 0);
    CHECK(near_to(jitter::current(&list).x, first.x) && near_to(jitter::current(&list).y, first.y));
    const int other = 0;
    jitter::on_viewports(&other, 1, &game, out);
    CHECK(jitter::on_targets(&other, true, out) == 1);
    CHECK(near_to(out[0].TopLeftX, first.x) && near_to(out[0].TopLeftY, first.y));

    // Image suivante : autre décalage.
    jitter::next_frame();
    jitter::on_reset(&list);
    jitter::on_viewports(&list, 1, &game, out);
    CHECK(jitter::on_targets(&list, true, out) == 1);
    const jitter::Offset second = jitter::current(&list);
    CHECK(!near_to(first.x, second.x) || !near_to(first.y, second.y));

    // Éclairage de la peau : seulement avec une autre profondeur, les deux textures en plein écran, et après la
    // pré-passe (profondeur de la scène connue).
    const int scene_depth = 0, skin_depth = 0;
    CHECK(jitter::is_skin_light(&skin_depth, &scene_depth, true, true));
    CHECK(!jitter::is_skin_light(&scene_depth, &scene_depth, true, true));
    CHECK(!jitter::is_skin_light(&skin_depth, nullptr, true, true));
    CHECK(!jitter::is_skin_light(nullptr, &scene_depth, true, true));
    CHECK(!jitter::is_skin_light(&skin_depth, &scene_depth, false, true));
    CHECK(!jitter::is_skin_light(&skin_depth, &scene_depth, true, false));

    jitter::set_enabled(false);
    CHECK(near_to(jitter::current(&list).x, 0));
    return 0;
}
