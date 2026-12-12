// Ombres : saute les objets entièrement hors de leur cascade (notes/bench/b4.md, « The census in game »). Le jeu
// dessine dans chaque cascade beaucoup d'objets qui n'en touchent pas le carré : ils ne peuvent rien y écrire.
// - Seulement le décor fixe : deux vertex shaders connus, qui ne font que deux matrices (objet, puis cascade), sans
//   vent ni os. Tout autre dessin, et tout objet dont la boîte n'est pas connue, est dessiné comme d'habitude.
// - La boîte d'un objet vient de ses vrais sommets, recopiés une fois depuis la carte. Elle est oubliée si le jeu
//   réécrit ou remplace ces tampons, et remesurée de temps en temps : une différence coupe le tri pour la partie.
// - La mémoire du jeu n'est que lue.
// Le même tri sert à l'image elle-même (notes/bench/b4.md, « Objects drawn but never seen ») : objets entièrement hors
// du champ de la caméra, dans la pré-passe de profondeur et dans la scène. Seulement les vertex shaders dont la position
// est exactement projection x vue x objet x sommet (tools/re/position_check.py). À l'essai : coupé par défaut.
// Réglage « Skip Unseen Shadow Objects » du menu, On par défaut. Les objets sont suivis depuis la création du device : si
// le réglage est coupé à ce moment, rien n'est suivi et le remettre ne vaut qu'au lancement suivant.
// Essais : nier_fsr_bench\shadowtrim.txt change de mode en cours de partie (sans passer outre le réglage) : « on », « off », ou « check » (rien n'est sauté ; la carte compte les pixels
// que les dessins à sauter affichent vraiment, il doit y en avoir zéro ; résultat dans le journal). « view » et
// « noview » : active ou coupe le tri de l'image ; « check » le vérifie aussi, à part.
#pragma once

#include <d3d12.h>

#include <cstddef>
#include <cstdint>

namespace shadow_trim {

void on_device(ID3D12Device* device, bool wanted);
bool ready();

void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc);
// Le jeu écrit `size` octets dans `target` (0 : jusqu'à la fin).
void on_copy(ID3D12Resource* target, UINT64 offset, UINT64 size);
void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print);
// Les interceptions ont été coupées : des écritures ont pu passer inaperçues.
void forget_all();

void on_list_reset(const void* list);
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);
void on_vertex_buffers(const void* list, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views);
void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view);

// Vrai : ce dessin indexé est à sauter. Sinon, appeler after_draw une fois le dessin enregistré.
bool skip_draw(ID3D12GraphicsCommandList* list, const void* pipeline, UINT count, UINT instances, UINT first, INT base);
void after_draw(ID3D12GraphicsCommandList* list);

// Pendant une mesure (capture/pass_cost), c'est elle qui demande ou interdit chaque tri.
struct Measured {
    bool shadows = false, view = false;
};
// À chaque Present. `wanted` : le réglage du menu, qui vaut pour les deux tris. `measured` : nul hors mesure.
void on_present(ID3D12CommandQueue* queue, bool wanted, const Measured* measured);

// Dernière vérification finie, des ombres ou de l'image.
struct Check {
    unsigned frames = 0;
    unsigned outside = 0;  // dessins jugés hors du carré, ou du champ
    unsigned wrong = 0;    // dont certains pixels se voyaient : une erreur du tri
    unsigned late = 0;     // erreurs dues à une matrice que le jeu a réécrite après l'enregistrement du dessin
    unsigned inside = 0;   // dessins gardés, pour contrôle
    unsigned shown = 0;    // dont la carte a bien vu des pixels
};
Check last_check(bool view = false);

struct Counts {
    struct Sort {
        uint64_t tested = 0, skipped = 0, indices = 0;  // indices : ceux des dessins sautés
    };
    Sort shadows, view;
    unsigned forgotten = 0, rechecked = 0;
    size_t known = 0, refused = 0, waiting = 0;
    bool broken = false;
};
Counts take();

}  // namespace shadow_trim
