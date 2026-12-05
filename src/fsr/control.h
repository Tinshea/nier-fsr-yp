// Décide quand lancer FSR : une fois par image, au moment où le jeu quitte la scène pour le bloom.
// Le réglage « FSR 3.1 » du menu active à la fois le jitter et FSR.
#pragma once

#include <d3d12.h>

namespace fsr_control {

void on_reset(const void* list);
// Pré-passe de profondeur : début de la scène d'une image.
void on_prepass(const void* list, const void* depth);
// Passe de géométrie de la scène, dans la texture `color`.
void on_scene(const void* list, const void* color);
void on_barriers(const void* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers);
// Le jeu va brancher une seule cible, décrite par `target`. À appeler avant de transmettre l'appel.
void on_targets(ID3D12GraphicsCommandList* list, const D3D12_RESOURCE_DESC& target, bool has_depth);
void on_present(ID3D12CommandQueue* queue);

}  // namespace fsr_control
