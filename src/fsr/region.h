// P2 : rendu réduit dans des cibles pleine taille. Entre la pré-passe de profondeur et le début du bloom, les
// passes dont la cible a la taille de l'écran (ou la moitié, le quart...) ne dessinent que le coin supérieur
// gauche, de taille `affichage / ratio`. FSR lit cette zone et écrit l'image pleine taille.
#pragma once

#include <d3d12.h>

namespace region {

// Ratio d'agrandissement (1 = désactivé). Fixé au lancement.
void configure(float ratio);
float ratio();
bool enabled();

// Ratio de chaque mode (0 Native AA, 1 Quality, 2 Balanced, 3 Performance, 4 Ultra Performance), les mêmes que
// ceux de FidelityFX (FFX_UPSCALE_QUALITY_MODE_*, vérifié par upscaler_test). 0 si le mode n'existe pas.
float ratio_for_mode(int mode);

// L'échelle de rendu de NAMS n'est pas 1 : aucun mode ne peut réduire la zone (d3d12_hooks, à la swap chain).
void block();
bool blocked();

// Taille de la zone de rendu pour un affichage W x H.
void render_size(UINT width, UINT height, UINT& render_width, UINT& render_height);

// La pré-passe de profondeur commence sur cette command list : les passes qui suivent sont réduites, jusqu'à end().
void begin(const void* list, UINT width, UINT height);
void end(const void* list);
void on_reset(const void* list);

// Les cibles de la command list changent (taille de la première cible, ou de la profondeur seule).
// Renvoie vrai si le facteur de réduction a changé : à l'appelant de renvoyer viewports et scissors.
bool on_targets(const void* list, UINT width, UINT height);

// Les cibles courantes de cette command list sont réduites (les passes de classe U doivent lire la zone).
bool reduced(const void* list);
// La command list est entre la pré-passe et le bloom, quelle que soit sa cible courante.
bool active(const void* list);

// Viewports et scissors du jeu -> ceux à transmettre. Les valeurs du jeu sont retenues.
void scale_viewports(const void* list, UINT count, const D3D12_VIEWPORT* in, D3D12_VIEWPORT* out);
void scale_scissors(const void* list, UINT count, const D3D12_RECT* in, D3D12_RECT* out);

// Dernières valeurs du jeu, remises à l'échelle courante. 0 : le jeu n'en a pas défini.
UINT current_viewports(const void* list, D3D12_VIEWPORT* out);
UINT current_scissors(const void* list, D3D12_RECT* out);

}  // namespace region
