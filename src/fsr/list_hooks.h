// Interceptions qui alimentent list_state. Reset et les deux CBV racine sont déjà interceptés ailleurs :
// leurs interceptions transmettent elles-mêmes à list_state.
#pragma once

#include <d3d12.h>

#include "fsr/list_state.h"

namespace list_state {

void patch_list(void* list);

// Fonctions d'origine de cette command list, pour restore().
Calls original_calls(ID3D12GraphicsCommandList* list);

}  // namespace list_state
