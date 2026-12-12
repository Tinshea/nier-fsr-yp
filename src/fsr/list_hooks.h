// Interceptions qui alimentent list_state. Reset et les deux CBV racine sont déjà interceptés ailleurs :
// leurs interceptions transmettent elles-mêmes à list_state.
#pragma once

#include <d3d12.h>

#include <unordered_map>

#include "fsr/list_state.h"

namespace list_state {

void patch_list(void* list);

// P2 : version d'un pipeline du jeu dont le pixel shader lit la zone réduite. Avant chaque dessin, elle est liée
// à la place de l'original quand les cibles courantes sont réduites (region::reduced), et seulement alors.
void set_region_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant);
// P2 : version liée pendant tout le rendu réduit (region::active), même si la cible courante n'est pas réduite :
// une passe vers une petite texture de taille fixe qui lit une texture d'écran.
void set_window_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant);
// P4 : version liée à la place de l'original dans tous les cas.
void set_always_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant);
// Remplace d'un coup toutes les versions (réglages changés en cours de partie, capture/frame_graph).
void replace_variants(std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> region,
                      std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> window,
                      std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> always);
// Recherche (capture/pass_swap) : versions liées avant toutes les autres pendant une mesure ; table vide : aucune.
void set_measured(std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> measured);
void choose_pipeline(ID3D12GraphicsCommandList* list);
void on_list_reset(ID3D12GraphicsCommandList* list);

// Fonctions d'origine de cette command list, pour restore().
Calls original_calls(ID3D12GraphicsCommandList* list);

}  // namespace list_state
