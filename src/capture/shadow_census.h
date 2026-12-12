// Recherche : où sont les objets dessinés dans les ombres (notes/bench/b4.md, « What the shadow cascades draw for
// nothing »). Relève une image : chaque dessin des quatre cascades, sa boîte englobante vue de la lumière (calculée
// avec ses vrais sommets), les matrices des ombres et la caméra. Rien n'est modifié, le rendu est inchangé.
//
// Actif seulement si nier_fsr_shadowcensus.flag existe quand le jeu crée son device : les tampons doivent être suivis
// depuis le début. nier_fsr_bench\shadowcensus.txt (son contenu : un nom) lance un relevé, écrit dans
// nier_fsr_bench\shadowcensus_<nom>.txt. L'image qui suit est longue (jusqu'à 1 Go de sommets recopiés).
// Lecture : tools/bench/shadow_census.py.
#pragma once

#include <d3d12.h>

#include <cstdint>

#include "camera/camera.h"

namespace capture::shadow_census {

// À la création du device : lit le drapeau.
void on_device(ID3D12Device* device);
bool enabled();

void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc);
void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print);

void on_list_reset(const void* list);
void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth);
void on_viewport(const void* list, const D3D12_VIEWPORT& viewport);
void on_vertex_buffers(const void* list, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views);
void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view);
// Constantes graphiques du jeu, avant tout remplacement par shadow_cache.
void on_cbv(UINT root, D3D12_GPU_VIRTUAL_ADDRESS address);
void on_camera(const camera::Block& block);

// Un dessin du jeu, avant que le plugin ne décide de le sauter. Sans indices, `base` est le premier sommet.
void on_draw(const void* list, const void* pipeline, bool indexed, UINT count, UINT instances, UINT first, INT base);

void on_present(ID3D12CommandQueue* queue);

}  // namespace capture::shadow_census
