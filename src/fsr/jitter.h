// Jitter : décale d'une fraction de pixel le viewport des passes de géométrie de la scène, d'une façon
// différente à chaque image. FSR en a besoin pour reconstituer des détails plus fins qu'un pixel.
//
// Le décalage (x, y) en pixels, vers la droite et vers le bas, est celui à transmettre à FSR.
#pragma once

#include <d3d12.h>

namespace jitter {

struct Offset {
    float x = 0;
    float y = 0;
};

constexpr unsigned kPhases = 8;  // pour une échelle de rendu 1.0

Offset sequence(unsigned index);  // suite de Halton (2, 3), dans [-0,5 ; 0,5]

// Longueur du cycle : kPhases multiplié par le carré du facteur d'agrandissement.
void set_phases(unsigned count);

// Une image est présentée : la suivante aura le décalage suivant. Toutes les passes d'une même image
// doivent partager le même, sinon la profondeur d'un objet et ses couleurs ne coïncident plus (noir).
void next_frame();

void set_enabled(bool enabled);
bool enabled();

// Une command list repart de zéro.
void on_reset(const void* list);

// Le jeu définit ses viewports. `out` reçoit ceux à transmettre réellement.
void on_viewports(const void* list, UINT count, const D3D12_VIEWPORT* viewports, D3D12_VIEWPORT* out);

// Le jeu change de cibles. `scene` : passe de géométrie de la scène, pré-passe de profondeur comprise.
// Renvoie le nombre de viewports à redéfinir (0 : rien à faire).
UINT on_targets(const void* list, bool scene, D3D12_VIEWPORT* out);

// Éclairage de la peau : seule passe de géométrie de la scène dessinée avec sa propre profondeur. Le matériau de la peau
// lit ensuite ce résultat à sa position à l'écran : il lui faut le même décalage, sinon la lumière glisse sur la peau.
// `hdr_screen` : la cible est R11G11B10F en plein écran et n'est pas la couleur de la scène ; `depth_screen` : la
// profondeur est en plein écran.
inline bool is_skin_light(const void* depth, const void* scene_depth, bool hdr_screen, bool depth_screen) {
    return depth && scene_depth && depth != scene_depth && hdr_screen && depth_screen;
}

// La scène est copiée au milieu de son dessin, puis relue par un dessin plein écran, profondeur encore
// branchée. Décaler ce dessin-là déplacerait une seconde fois une image déjà décalée : plus de décalage
// jusqu'au prochain changement de cibles. Renvoie le nombre de viewports à redéfinir (0 : rien à faire).
UINT on_scene_copied(const void* list, D3D12_VIEWPORT* out);

// Décalage utilisé par la scène en cours de cette command list (nul si le jitter est coupé).
Offset current(const void* list);

}  // namespace jitter
