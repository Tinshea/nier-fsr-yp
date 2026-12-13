// Saute, dans la scène, les objets qui n'y montreront aucun pixel (notes/bench/b4.md, « Skipping what the pre-pass
// already found hidden »). Coupé par défaut.
//
// Le jeu dessine ses objets opaques deux fois : la pré-passe (profondeur « plus près ou égale », écrite), puis la scène
// (profondeur « égale », non écrite). Un objet dont aucun pixel n'a passé la pré-passe ne peut donc pas en passer dans
// la scène. La carte note la réponse pendant la pré-passe, et saute d'elle-même le second dessin (prédication D3D12).
// Le processeur ne connaît pas la réponse et n'en a pas besoin : ni caméra ni boîte, donc pas l'erreur du tri de
// l'image. Au moindre doute (objet dessiné deux fois, réglages différents, autre fil), l'objet est dessiné.
//
// Essais : « on », « off » ou « check » dans nier_fsr_bench\hiddenskip.txt (« check » : rien n'est sauté ; la carte dit
// si un dessin à sauter montre un pixel, il ne doit y en avoir aucun ; résultat dans le journal) ; « @hidden » pour capture/pass_cost.
#pragma once

#include <d3d12.h>

#include <cstdint>

namespace hidden_skip {

enum class Pass : unsigned char { None, Prepass, Scene };

void on_device(ID3D12Device* device);
// Toujours : le saut peut être demandé après la création des pipelines.
void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t pixel_print);

// Vrai quand le saut est demandé : les appels ci-dessous, sauf on_present, ne servent qu'alors.
bool active();
void on_list_reset(const void* list);
void on_targets(const void* list, Pass pass, const void* depth);
void on_depth_clear(const void* depth);
void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view);
// Le jeu branche (ou débranche, nul) sa propre condition : on ne touche plus à cette liste.
void on_predication(const void* list, const ID3D12Resource* buffer);

// Juste avant et juste après un dessin indexé du jeu, sur le même fil.
void before_draw(ID3D12GraphicsCommandList* list, const void* pipeline, UINT count, UINT instances, UINT first,
                 INT base);
void after_draw(ID3D12GraphicsCommandList* list);

// À chaque Present. `measured` : pendant une mesure (capture/pass_cost), c'est elle qui décide ; nul sinon.
// `queue` : pour la vérification seulement.
void on_present(const bool* measured, ID3D12CommandQueue* queue = nullptr);

struct Counts {
    uint64_t asked = 0;       // dessins de la pré-passe dont la carte note la réponse
    uint64_t conditional = 0;  // dessins de la scène que la carte peut sauter
    uint64_t unknown = 0;     // de la scène, assez gros, sans réponse : dessinés comme d'habitude
    uint64_t twins = 0;       // même objet deux fois dans la pré-passe
    // Vérification (« check ») : dessins de la scène relus, ceux qui auraient été sautés, et parmi eux ceux qui
    // montraient un pixel (des erreurs).
    uint64_t checked = 0, hidden = 0, wrong = 0;
};
Counts take();

}  // namespace hidden_skip
