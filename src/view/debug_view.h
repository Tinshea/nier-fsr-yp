// Vue de contrôle dessinée sur l'image finale : profondeur, ou mouvements reconstruits depuis la caméra.
// La profondeur est copiée dans une texture à nous pendant l'image ; le dessin utilise notre propre
// command list, soumise juste avant la présentation, pour ne pas toucher à l'état du jeu.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

#include "capture/dump.h"

namespace view {

enum class Mode { Off, Depth, Motion };

Mode mode();
void set_mode(Mode mode);
void cycle();

// Ajoute à la command list du jeu la copie de la profondeur. `state` est son état courant.
void copy_depth(ID3D12GraphicsCommandList* list, const capture::dump::Calls& calls, ID3D12Resource* depth,
                D3D12_RESOURCE_STATES state);

// `reprojection` peut être nul : la vue des mouvements affiche alors un fond neutre.
void render(IDXGISwapChain* chain, ID3D12CommandQueue* queue, const float* reprojection);

}  // namespace view
