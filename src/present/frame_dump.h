// Diagnostic de l'agrandissement : enregistre des images consécutives avant et après FSR, pour savoir où un
// défaut apparaît. Demandé en créant `nier_fsr_dump.flag` à côté du plugin ; les fichiers
// `nier_fsr_dump_NN_entree.bmp` et `nier_fsr_dump_NN_sortie.bmp` sont écrits au même endroit.
#pragma once

#include <d3d12.h>

namespace frame_dump {

constexpr unsigned kFrames = 12;

// Une fois par image. Vrai s'il faut enregistrer celle-ci.
bool begin_frame();

// Copie `texture` (R8G8B8A8, en état COPY_SOURCE) pour l'image courante.
void record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* texture, const char* name);

// Fin de l'image courante. Vrai quand la série est complète : attendre la carte graphique, puis write().
bool end_frame();
void write();

}  // namespace frame_dump
