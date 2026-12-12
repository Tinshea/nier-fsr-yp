// Décide quand lancer FSR : une fois par image, au moment où le jeu quitte la scène pour le bloom. Sans FSR mais avec
// la génération d'images, le même moment sert à préparer la profondeur et les mouvements, sans toucher à la scène.
// Le réglage « FSR 3.1 » du menu active à la fois le jitter et FSR.
#pragma once

#include <d3d12.h>

namespace fsr_control {

void on_reset(const void* list);
// Pré-passe de profondeur : début de la scène d'une image.
void on_prepass(const void* list, const void* depth);
// Passe de géométrie de la scène, dans la texture `color`.
void on_scene(const void* list, const void* color);
// La cible branchée n'est pas la scène (ou pas avec la profondeur de la scène).
void on_other_target(const void* list);
// P4 : la cible courante est la cible de vitesse des objets du jeu (RGBA8, avec sa profondeur).
void on_velocity(const void* list, const void* target);
// P3 : avant chaque dessin. Repère le début des transparents et y copie la scène (voir fsr/transparents.h).
void on_draw(ID3D12GraphicsCommandList* list, const ID3D12PipelineState* pipeline);
void on_barriers(const void* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers);
// Le jeu va brancher une seule cible, décrite par `target`. À appeler avant de transmettre l'appel.
// `resource` est cette cible, `backbuffer` vrai si c'est une image de la swap chain (P5 : interface).
void on_targets(ID3D12GraphicsCommandList* list, const D3D12_RESOURCE_DESC& target, bool has_depth,
                const void* resource, bool backbuffer);
void on_present(ID3D12CommandQueue* queue);

// Le plugin a du travail dans la scène : FSR, ou la génération d'images seule. Faux : les interceptions des command
// lists ne servent à rien.
bool needed();

// Réglages changés (zone de rendu, vitesse des objets) : FSR repart sans les images accumulées.
void request_reset();

// Totaux depuis le lancement, jamais remis à zéro (benchmark : état du jeu image par image).
struct Totals {
    unsigned long long prepasses = 0;   // pré-passes de profondeur vues (une par image de scène 3D)
    unsigned long long blooms = 0;      // fins de scène reconnues (passage au bloom)
    unsigned long long dispatches = 0;  // lancements de FSR, ou préparations de la génération d'images seule
};
Totals totals();

}  // namespace fsr_control
