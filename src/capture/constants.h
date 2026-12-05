// Copie des constantes envoyées aux shaders pendant un relevé (nier_fsr_cb_N.bin).
// Sert à retrouver les matrices caméra.
#pragma once

#include <d3d12.h>

#include <string>

namespace capture::constants {

// Enregistre une zone lisible par le processeur. Elle peut être libérée ensuite sans prévenir.
void track(D3D12_GPU_VIRTUAL_ADDRESS address, UINT64 size, const void* data);

// Suit les tampons lisibles par le processeur (adresse GPU -> adresse CPU).
void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc);

// Copie `size` octets à cette adresse GPU. Faux si le tampon est inconnu ou libéré.
bool read(D3D12_GPU_VIRTUAL_ADDRESS address, void* out, size_t size);

void begin();

// `context` décrit la passe en cours, `frame` l'image relevée.
void record(int frame, const std::string& context, const char* kind, unsigned root, D3D12_GPU_VIRTUAL_ADDRESS address);

void write(int capture_index);

}  // namespace capture::constants
