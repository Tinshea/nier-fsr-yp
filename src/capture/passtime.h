// Temps GPU par passe (P2, recherche du gain manquant) : pendant la première image d'un relevé avec l'inventaire
// actif, un horodatage est posé à chaque changement de cibles ou de shader. À la fin de l'image, les horodatages
// sont lus et la durée de chaque segment (jusqu'au suivant) est additionnée par étiquette dans
// nier_fsr_passtime_N.txt. Les horodatages sérialisent un peu le travail de la carte : à lire en relatif.
#pragma once

#include <d3d12.h>

#include <string>

namespace capture::passtime {

// Appelé à chaque Reset d'une command list : ses horodatages suivants forment un autre enregistrement.
void on_reset(const void* list);

// Pose un horodatage dans `list`. Sans effet au-delà de la capacité (4096 par image).
void mark(ID3D12GraphicsCommandList* list, const std::string& label);

// Lit les horodatages posés depuis le dernier appel (attend la carte) et écrit le fichier. `directory` finit par '\'.
void finish(ID3D12Device* device, ID3D12CommandQueue* queue, const std::wstring& directory, int index);

}  // namespace capture::passtime
