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
//
// Modèles allégés (notes/bench/b4.md, « The game's models waste vertex work ») : réglage « Lighter Shadow Models », coupé
// par défaut ; « lean » et « nolean » dans le même fichier passent outre jusqu'à la fin de la partie. Les dessins gardés dont les shaders ne lisent que la position (ombres et pré-passe du
// décor fixe) se font avec notre copie du modèle, sans sommets en double et mieux rangée. Le jeu retrouve ses tampons
// aussitôt après chaque dessin. L'empreinte du modèle est revérifiée avec sa boîte.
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
void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print,
                 uint64_t pixel_print);
// Les interceptions ont été coupées : des écritures ont pu passer inaperçues.
void forget_all();

void on_list_reset(const void* list);
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);
void on_vertex_buffers(const void* list, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views);
void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view);
void on_topology(const void* list, D3D12_PRIMITIVE_TOPOLOGY topology);

// Modèle allégé à dessiner à la place : brancher `vertices` et `indices`, dessiner `count` indices depuis 0, puis
// rebrancher `game_vertices` et `game_indices`. count = 0 : dessin habituel.
struct Swap {
    UINT slot = 0, count = 0;
    D3D12_VERTEX_BUFFER_VIEW vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
    D3D12_VERTEX_BUFFER_VIEW game_vertices{};
    D3D12_INDEX_BUFFER_VIEW game_indices{};
};

// Vrai : ce dessin indexé est à sauter. Sinon, appeler after_draw une fois le dessin enregistré. `swap` nul : jamais de
// modèle allégé pour ce dessin.
bool skip_draw(ID3D12GraphicsCommandList* list, const void* pipeline, UINT count, UINT instances, UINT first, INT base,
               Swap* swap = nullptr);
void after_draw(ID3D12GraphicsCommandList* list);

// Pendant une mesure (capture/pass_cost), c'est elle qui demande ou interdit chaque tri.
struct Measured {
    bool shadows = false, view = false, lean = false;
    bool learn_view = false, learn_lean = false;  // à suivre aussi dans les fenêtres témoins
};
// À chaque Present. `wanted` : le réglage du menu, qui vaut pour les deux tris. `measured` : nul hors mesure.
// `lean` : le réglage des modèles allégés, sans effet si `wanted` est faux.
void on_present(ID3D12CommandQueue* queue, bool wanted, const Measured* measured, bool lean = false);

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
    uint64_t lean_draws = 0, lean_before = 0, lean_after = 0;  // indices du jeu, et ceux dessinés à la place
    size_t lean_ready = 0, lean_refused = 0;
    size_t lean_starved = 0;  // sans modèle allégé faute de place, à réessayer
    unsigned lean_evicted = 0;  // places reprises à des modèles qui ne servaient plus
    UINT64 lean_bytes = 0;
};
Counts take();

// Tests seulement, avant tout dessin : autre taille de la mémoire des modèles allégés.
void limit_lean_memory(uint64_t block_size, size_t blocks);

}  // namespace shadow_trim
