// Cascade d'ombres lointaine dessinée une image sur deux (notes/bench/b4.md, « Far shadow cascade »). Le jeu dessine
// ses quatre cascades d'ombres dans les quatre quarts d'une texture carrée (R32F, profondeur R32_TYPELESS, 4096 ou
// 8192 selon lodmod), la plus lointaine dans le quart en bas à droite, avec le plus de dessins. Une image sur deux,
// ses dessins sont sautés et l'effacement de la texture épargne ce quart : l'ombre lointaine de l'image précédente
// reste en place. Le jeu calcule l'ombre de l'écran avec la caméra de l'image en cours : au loin, l'ombre peut avoir
// une image de retard. nier_fsr_shadowcache.flag l'active (essai), et il se coupe ou s'active en cours de partie.
#pragma once

#include <d3d12.h>

namespace shadow_cache {

// Actif (fichier drapeau présent).
bool enabled();

// Au Present : décide si la prochaine image saute la cascade lointaine.
void on_present();

// Cibles posées sur `list` (couleur et profondeur, nulles sinon).
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);

// Viewport posé sur `list`.
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);

// Ce dessin est à sauter (cascade lointaine, image sans elle).
bool skip_draw(const void* list);

// Effacement de `resource` : si c'est la texture des ombres effacée en entier une image sans cascade lointaine,
// remplit `rects` avec les trois autres quarts et renvoie 3 ; sinon 0.
unsigned clear_rects(ID3D12Resource* resource, UINT count, D3D12_RECT (&rects)[3]);

void on_list_reset(const void* list);

struct Counts {
    unsigned skipped_frames = 0;
    unsigned skipped_draws = 0;
};
Counts take();

}  // namespace shadow_cache
