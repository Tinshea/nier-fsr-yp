// Recherche : coût réel de chaque passe du jeu, mesuré en la coupant (notes/bench/b4.md, « Cost of each pass »).
// Les horodatages par passe (passtime) comptent aussi de l'attente ; ici, seule compte la durée des images.
//
// nier_fsr_bench\passcost.txt lance la mesure, à tout moment : une ligne « fenêtre calage tours » (secondes, secondes,
// nombre), puis une ligne par élément : « nom empreinte empreinte... » (débuts d'empreinte de pixel shader, de vertex
// shader pour un pipeline sans pixel shader, ou de compute shader). Chaque élément est coupé entre deux fenêtres où
// rien ne l'est ; son coût est la différence avec leur moyenne. Les images suivant chaque bascule (calage) ne
// comptent pas. Résultat ajouté à nier_fsr_bench\passcost_result.txt ; le fichier de demande est effacé au début.
// Ombres : un élément fait de mots en « @ » vise les dessins de la texture des cascades qui remplissent toutes ses
// conditions : « @c0 » à « @c3 » (cascade, de la plus proche à la plus lointaine ; plusieurs possibles), « @lt600 » ou
// « @ge600 » (indices du dessin, instances comprises). « @point » les garde mais les réduit à un pixel (cadre de
// 1x1) : ce qui reste est le travail sur les sommets, ce qui est gagné est le remplissage. Attention : le cadre
// remis ensuite peut être faux (b4_s55), les cascades suivantes sont alors coupées aussi ; fiable pour @c3 seulement. Le résultat donne aussi,
// par cascade et par taille, le nombre de dessins et d'indices par image.
// « @trim » : au lieu de couper, laisse agir le tri des ombres (fsr/shadow_trim, avec son drapeau), inactif dans les
// fenêtres témoins ; le coût affiché est ce que le tri fait gagner, temps de calcul compris. « @view » : de même pour
// le tri de l'image ; celui des ombres est alors coupé partout, sauf si la ligne porte aussi « @trim ». « @lean » : de
// même pour les modèles allégés ; « @hidden » : de même pour le saut des objets cachés (fsr/hidden_skip) ;
// « @once » : de même pour les ombres écrites une seule fois (fsr/shadow_once).
// « empreinte=fichier.cso » : au lieu de couper, dessine avec ce pixel shader (capture/pass_swap, avec son drapeau). Le
// coût affiché est alors ce que ce remplacement fait gagner.
// Une passe dont d'autres dépendent (la pré-passe de profondeur) ne se mesure pas ainsi : ce qui suit change aussi.
#pragma once

#include <d3d12.h>

#include <cstdint>

namespace capture::pass_cost {

// Pipeline créé par le jeu ; `print` : empreinte du shader (0 : aucun, pas retenu).
void on_pipeline(const void* pipeline, uint64_t print);

// Vrai si ce dessin ou ce calcul du jeu doit être ignoré en ce moment.
bool skip(const void* pipeline);

// Vrai pendant une mesure : les appels ci-dessous ne servent qu'alors.
bool running();
// Pendant une mesure : ce que l'élément en cours demande à fsr/shadow_trim, et ce qu'un des éléments demandera (préparé
// dès le début, pour que les fenêtres témoins coûtent pareil).
struct Trims {
    bool shadows = false, view = false, lean = false, hidden = false, once = false;
    bool any_view = false, any_lean = false;
};
Trims trims();
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);
void on_scissor(const void* list, const D3D12_RECT& rect);
void on_list_reset(const void* list);

enum class Shadow { Draw, Skip, Point };
// Dessin de `indices` indices (instances comprises). Point : le dessiner avec un cadre de 1x1, puis remettre `rect`.
Shadow shadow_draw(const void* list, uint64_t indices, D3D12_RECT& rect);

// À chaque Present du jeu.
void on_present();

}  // namespace capture::pass_cost
