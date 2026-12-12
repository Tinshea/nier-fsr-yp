// Recherche : coût réel de chaque passe du jeu, mesuré en la coupant (notes/bench/b4.md, « Cost of each pass »).
// Les horodatages par passe (passtime) comptent aussi de l'attente ; ici, seule compte la durée des images.
//
// nier_fsr_bench\passcost.txt lance la mesure, à tout moment : une ligne « fenêtre calage tours » (secondes, secondes,
// nombre), puis une ligne par élément : « nom empreinte empreinte... » (débuts d'empreinte de pixel shader, de vertex
// shader pour un pipeline sans pixel shader, ou de compute shader). Chaque élément est coupé entre deux fenêtres où
// rien ne l'est ; son coût est la différence avec leur moyenne. Les images suivant chaque bascule (calage) ne
// comptent pas. Résultat ajouté à nier_fsr_bench\passcost_result.txt ; le fichier de demande est effacé au début.
// Une passe dont d'autres dépendent (la pré-passe de profondeur) ne se mesure pas ainsi : ce qui suit change aussi.
#pragma once

#include <cstdint>

namespace capture::pass_cost {

// Pipeline créé par le jeu ; `print` : empreinte du shader (0 : aucun, pas retenu).
void on_pipeline(const void* pipeline, uint64_t print);

// Vrai si ce dessin ou ce calcul du jeu doit être ignoré en ce moment.
bool skip(const void* pipeline);

// À chaque Present du jeu.
void on_present();

}  // namespace capture::pass_cost
