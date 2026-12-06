// Interceptions qui alimentent list_state. Reset et les deux CBV racine sont déjà interceptés ailleurs :
// leurs interceptions transmettent elles-mêmes à list_state.
#pragma once

#include <d3d12.h>

#include "fsr/list_state.h"

namespace list_state {

void patch_list(void* list);

// P2 : version d'un pipeline du jeu dont le pixel shader lit la zone réduite. Avant chaque dessin, elle est liée
// à la place de l'original quand les cibles courantes sont réduites (region::reduced), et seulement alors.
void set_region_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant);
// P4 : version liée à la place de l'original dans tous les cas.
void set_always_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant);
void choose_pipeline(ID3D12GraphicsCommandList* list);
void on_list_reset(ID3D12GraphicsCommandList* list);

// Fonctions d'origine de cette command list, pour restore().
Calls original_calls(ID3D12GraphicsCommandList* list);

}  // namespace list_state
