// Ombres lointaines dessinées à tour de rôle (notes/bench/b4.md, « Far shadow cascades in turn »). Le jeu dessine ses
// quatre cascades d'ombres dans les quatre quarts d'une texture carrée (R32F, profondeur R32_TYPELESS). Les cascades 2
// et 3, les plus lointaines, font environ les deux tiers du coût : une seule des deux est redessinée par image.
// - Les dessins de l'autre sont sautés, et l'effacement de la texture épargne son quart.
// - Les shaders qui lisent les ombres prennent les matrices des cascades dans un seul bloc de constantes : une copie
//   leur est branchée, avec la matrice que la cascade gardée avait à son dessin. Une ombre fixe reste donc exactement à
//   sa place ; seule l'ombre lointaine d'un objet qui bouge a une image de retard. La mémoire du jeu n'est pas écrite.
// - Caméra qui tourne ou se déplace vite : tout est redessiné à chaque image (shadow_schedule.h).
// Réglage « Half-Rate Distant Shadows », actif par défaut, appliqué aussitôt ; seulement avec FSR (sans FSR, les
// interceptions sont rendues au jeu). nier_fsr_fullshadows.flag le coupe en cours de partie, pour comparer.
#pragma once

#include <d3d12.h>

namespace shadow_cache {

// Option active.
bool enabled();

// Au Present : décide quelle cascade la prochaine image saute.
void on_present(bool wanted);

// Cibles posées sur `list` (couleur et profondeur, nulles sinon).
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);

// Viewport posé sur `list`.
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);

// Ce dessin est à sauter.
bool skip_draw(const void* list);

// Effacement de `resource` : si c'est la texture des ombres effacée en entier une image qui garde une cascade, remplit
// `rects` avec les trois autres quarts et renvoie 3 ; sinon 0.
unsigned clear_rects(ID3D12Resource* resource, UINT count, D3D12_RECT (&rects)[3]);

// Constantes graphiques branchées par le jeu : adresse à brancher (la même, ou celle de notre copie).
D3D12_GPU_VIRTUAL_ADDRESS on_cbv(ID3D12GraphicsCommandList* list, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address);

void on_list_reset(const void* list);

struct Counts {
    unsigned skipped_frames = 0;  // images avec une cascade gardée
    unsigned skipped_draws = 0;
    unsigned moving_frames = 0;   // images où la caméra allait trop vite
    unsigned failed = 0;          // constantes non remplacées alors qu'il le fallait
};
Counts take();

}  // namespace shadow_cache
