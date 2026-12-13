// Ombres écrites une seule fois (notes/bench/b4.md, « A trace of the port: every shadow is written twice »). Réglage
// « Single-Pass Shadows » du menu, actif par défaut.
//
// Le jeu dessine ses cascades d'ombres dans deux textures à la fois : la profondeur, et une copie R32F où un pixel
// shader écrit la même profondeur moins un petit décalage. Presque toutes ses passes lisent la profondeur ; la copie ne
// sert qu'aux surfaces transparentes. Sans elle, la carte n'a plus aucun pixel à calculer pour les modèles pleins.
//
// 1. Les vues de la copie (descripteurs rangés par NAMS, recopiés à chaque envoi de commandes) sont refaites vers la
//    profondeur : tout shader qui lisait la copie lit alors la profondeur, même un shader jamais vu. Écrites sur le fil
//    qui enregistre les dessins, le même que celui des recopies.
// 2. Quelques images plus tard, les ombres sont dessinées sans la copie. Retour au jeu dans l'ordre inverse.
// Le décalage est rendu au shader connu des surfaces transparentes ; sa part qui suit la pente est abandonnée.
//
// Au moindre doute (aucune vue connue, copie lue pendant que la profondeur est encore écrite), la façon du jeu revient.
// Essais : « on » ou « off » dans nier_fsr_bench\shadowonce.txt passe avant le menu, « menu » le lui rend ; « @once » pour capture/pass_cost.
#pragma once

#include <d3d12.h>

#include <cstdint>
#include <vector>

namespace shadow_once {

// Images entre le changement des vues et l'arrêt (ou le retour) de la copie.
constexpr unsigned kMargin = 8;
// Décalage fixe que le jeu retire à la profondeur (22da10b4, f9190aac).
constexpr float kBias = 0.0001f;

// Suit les vues que le jeu crée. Après les autres interceptions des mêmes cases : celles-ci préviennent on_srv et on_uav.
void on_device(ID3D12Device* device);
// Une vue vient d'être créée (après l'appel d'origine).
void on_srv(ID3D12Device* device, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
            D3D12_CPU_DESCRIPTOR_HANDLE handle);
void on_uav(D3D12_CPU_DESCRIPTOR_HANDLE handle);
void on_pipeline(ID3D12Device* device, ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                 uint64_t pixel_print);

// Vrai quand quelque chose est changé ou sur le point de l'être : les appels ci-dessous ne servent qu'alors.
bool active();
void on_list_reset(const void* list);
// Cibles demandées par le jeu. Vrai : ne brancher que la profondeur.
bool on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth,
                const D3D12_CPU_DESCRIPTOR_HANDLE* color_view, const D3D12_CPU_DESCRIPTOR_HANDLE* depth_view);
// Vrai : cet effacement de la copie est inutile.
bool skip_clear(const void* resource);
// Barrières à poser à la place de celles du jeu (peut être vide), ou nul. Valable jusqu'au prochain appel du même fil.
const std::vector<D3D12_RESOURCE_BARRIER>* on_barriers(UINT count, const D3D12_RESOURCE_BARRIER* barriers);

// Pipeline à lier à la place de `game` pour ce dessin, ou nul. Rebranche la copie si ce dessin en a besoin.
ID3D12PipelineState* choose(ID3D12GraphicsCommandList* list, ID3D12PipelineState* game);

// À chaque Present. `setting` : le réglage du menu. `measured` : pendant une mesure (capture/pass_cost), c'est elle qui
// décide ; nul sinon.
void on_present(bool setting, const bool* measured);
// Les interceptions des command lists ont été rendues au jeu ou reprises : ce qui était noté ne vaut plus.
void forget_all();

struct Counts {
    uint64_t alone = 0;      // dessins faits sans la copie
    uint64_t untouched = 0;  // dessins d'ombres d'un pipeline inconnu, faits comme le jeu
    uint64_t readers = 0;    // dessins du shader des surfaces transparentes, avec le décalage rendu
    uint64_t openings = 0;   // fois où la profondeur a été ouverte à une lecture de plus
    unsigned views = 0;      // vues de la copie connues
    bool skipping = false;
    bool failed = false;
};
Counts take();

}  // namespace shadow_once
