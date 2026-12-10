// Inventaire des passes (P1 de SPEC_AMD.md) : pour chaque passe d'une image, ses cibles, viewport, scissor,
// shaders, textures d'écran branchées et constantes. Observation seule.
//
// Inactif sauf si nier_fsr_inventory.flag existe quand le jeu crée son device : les descripteurs doivent être
// suivis depuis le début. Le relevé suit celui de frame_graph (nier_fsr_capture.flag) et s'écrit dans
// nier_fsr_passes_N.jsonl, les shaders dans nier_fsr_shaders\<empreinte>.cso. Lecture : tools/passes.py.
#pragma once

#include <d3d12.h>

#include <string>

namespace capture::inventory {

// Nom d'une texture suivie, ou chaîne vide (texture du jeu chargée du disque : sans intérêt ici).
using Namer = std::string (*)(const void* resource);

// `forced` : sans le fichier drapeau (test).
void install(ID3D12Device* device, Namer namer, bool forced = false);
bool active();

void on_graphics_pipeline(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);
void on_root_signature(const void* signature, const void* data, size_t size);
// Les constantes du jeu peuvent vivre en mémoire de la carte graphique : on retient où sont les tampons et
// ce qui y est copié depuis la mémoire d'envoi.
void on_buffer(D3D12_GPU_VIRTUAL_ADDRESS address, UINT64 size, D3D12_HEAP_TYPE heap);
void on_copy(D3D12_GPU_VIRTUAL_ADDRESS target, D3D12_GPU_VIRTUAL_ADDRESS source, UINT64 size);

// Ce que le jeu a demandé pour la passe en cours.
struct Pass {
    std::string targets;  // noms séparés par des virgules
    std::string depth;
    D3D12_VIEWPORT viewport{};
    D3D12_RECT scissor{};
};

// Recherche de cause (P2) : les dessins et calculs dont le shader figure dans nier_fsr_p2skip.txt (début d'empreinte
// en hexadécimal, séparés par des espaces ou des lignes) sont ignorés. Le fichier est relu une fois par seconde.
// Seulement quand l'inventaire est actif.
bool skipped(const void* pipeline);

// Étiquette courte d'un pipeline suivi ("ps xxxxxxxx [état]" ou "cs xxxxxxxx", début de l'empreinte), ou vide.
std::string label(const void* pipeline);

void begin();
// Un dessin (ou un calcul) du jeu sur `list`. Les dessins identiques d'une même passe sont comptés ensemble.
void draw(const void* list, const Pass& pass, bool compute);
// `directory` finit par '\'.
void write(const std::wstring& directory, int index);

}  // namespace capture::inventory
