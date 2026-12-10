// Calculs du jeu réduits à la zone de rendu (notes/bench/b4.md, « Game compute over the whole screen ») : avec un mode
// FSR, la scène n'est dessinée que dans le coin supérieur gauche des cibles pleine taille (P2), mais deux calculs
// du jeu travaillent encore sur tout l'écran : le choix des deux volumes de lumière les plus proches de chaque pixel
// (cs 11e63974, groupes 32x18, 0,85 ms en Quality) et le tri des lumières par tuile (cs 3d6ebaa8, groupes 32x30,
// 0,22 ms). Leur nombre de groupes est ramené à ce qui couvre la zone ; le reste de l'écran n'est lu par personne.
// nier_fsr_fullcompute.flag les laisse sur tout l'écran, pour comparer.
#pragma once

#include <d3d12.h>

namespace compute_region {

// Pipeline de calcul créé par le jeu.
void on_pipeline(const void* pipeline, const D3D12_SHADER_BYTECODE& cs);

// Avant un Dispatch du jeu : réduit x et y si c'est l'un des deux calculs, dans la zone de rendu.
void adjust(const void* list, const void* pipeline, UINT& x, UINT& y);

}  // namespace compute_region
