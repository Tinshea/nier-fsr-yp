// Zone de rendu réduite : quelles cibles sont réduites, de combien, et comment viewports et scissors suivent.
#include <cstdio>

#include "fsr/region.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    int list = 0;
    CHECK(region::ratio_for_mode(0) == 1.0f && region::ratio_for_mode(1) == 1.5f && region::ratio_for_mode(2) == 1.7f &&
          region::ratio_for_mode(3) == 2.0f && region::ratio_for_mode(4) == 3.0f);
    CHECK(region::ratio_for_mode(-1) == 0.0f && region::ratio_for_mode(5) == 0.0f);
    CHECK(!region::enabled());
    region::configure(2.0f);
    CHECK(region::enabled());
    UINT w, h;
    region::render_size(2560, 1440, w, h);
    CHECK(w == 1280 && h == 720);
    region::configure(1.5f);
    region::render_size(2560, 1440, w, h);
    CHECK(w == 1707 && h == 960);
    region::configure(2.0f);

    // Avant la pré-passe : rien n'est réduit.
    CHECK(!region::on_targets(&list, 2560, 1440));
    D3D12_VIEWPORT game{0, 0, 2560, 1440, 0, 1}, out[1];
    region::scale_viewports(&list, 1, &game, out);
    CHECK(out[0].Width == 2560);

    region::begin(&list, 2560, 1440);
    CHECK(region::on_targets(&list, 2560, 1440));  // le facteur passe de 1 à 0,5
    D3D12_VIEWPORT again[1];
    CHECK(region::current_viewports(&list, again) == 1);
    CHECK(again[0].Width == 1280 && again[0].Height == 720 && again[0].TopLeftX == 0);

    D3D12_RECT unlimited{0, 0, 16384, 16384}, rect_out[1];
    region::scale_scissors(&list, 1, &unlimited, rect_out);
    CHECK(rect_out[0].right == 1280 && rect_out[0].bottom == 720);

    // Demi-résolution : la zone est ramenée à la moitié aussi.
    CHECK(!region::on_targets(&list, 1280, 720));  // même facteur 0,5 : rien à renvoyer
    D3D12_VIEWPORT half{0, 0, 1280, 720, 0, 1};
    region::scale_viewports(&list, 1, &half, out);
    CHECK(out[0].Width == 640 && out[0].Height == 360);

    // Un niveau de mips : la cible reste de 1280 mais le viewport du jeu est de 640.
    D3D12_VIEWPORT mip{0, 0, 640, 360, 0, 1};
    region::scale_viewports(&list, 1, &mip, out);
    CHECK(out[0].Width == 320 && out[0].Height == 180);

    // Atlas d'ombres : jamais réduit.
    CHECK(region::on_targets(&list, 8192, 8192));
    D3D12_VIEWPORT atlas{0, 0, 4096, 4096, 0, 1};
    region::scale_viewports(&list, 1, &atlas, out);
    CHECK(out[0].Width == 4096);
    region::scale_scissors(&list, 1, &unlimited, rect_out);
    CHECK(rect_out[0].right == 16384);

    // Après FSR : plus rien n'est réduit, même à la taille de l'écran.
    region::on_targets(&list, 2560, 1440);
    region::end(&list);
    CHECK(region::on_targets(&list, 2560, 1440));
    region::scale_viewports(&list, 1, &game, out);
    CHECK(out[0].Width == 2560);
    region::on_reset(&list);
    return 0;
}
