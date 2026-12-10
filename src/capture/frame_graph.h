// Relevé du déroulé d'une image : cibles de rendu, dessins, copies et transitions.
// Observation seule. Déclenché par la touche Fin, ou par un fichier nier_fsr_capture.flag.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace capture {

void on_device(ID3D12Device* device);
void on_queue(ID3D12CommandQueue* queue);
void on_swap_chain(IDXGISwapChain* chain);
void on_texture(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc);
void on_buffer(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc);
void on_present(IDXGISwapChain* chain);
// Temps par passe (capture/passtime.h) : pose un horodatage étiqueté dans une liste du plugin, seulement pendant
// l'image mesurée d'un relevé avec nier_fsr_passtime.flag. Sert à séparer FSR de la génération d'images.
void mark_plugin_work(ID3D12GraphicsCommandList* list, const char* label);

}  // namespace capture
