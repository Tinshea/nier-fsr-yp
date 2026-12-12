// Recherche : combien d'objets le jeu dessine-t-il pour rien (notes/bench/b4.md, « Objects drawn but never seen ») ?
// Relève une image : pour chaque dessin de la pré-passe de profondeur et de la scène, la carte graphique compte les
// triangles restés dans le champ, les pixels calculés et les pixels qui ont passé le test de profondeur. Rien n'est
// modifié, le rendu est inchangé.
//
// nier_fsr_bench\hidden.txt lance les relevés, à tout moment : « nom images secondes » (nombre de relevés et temps
// entre deux, 1 et 0 par défaut). Résultat ajouté à nier_fsr_bench\hidden_<nom>.txt. Lecture :
// tools/bench/hidden_census.py. L'image relevée est un peu plus lente ; les autres ne coûtent rien de plus.
#pragma once

#include <d3d12.h>

#include <cstdint>

namespace capture::hidden_census {

enum class Pass : unsigned char { None, Prepass, Scene };

void on_device(ID3D12Device* device);
// Toujours : un relevé peut être demandé après la création des pipelines.
void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print,
                 uint64_t pixel_print);

// Vrai pendant un relevé : les appels ci-dessous ne servent qu'alors.
bool busy();
void on_list_reset(const void* list);
void on_targets(const void* list, Pass pass);
void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view);

// Juste avant et juste après un dessin du jeu, sur le même fil.
void before_draw(ID3D12GraphicsCommandList* list, const void* pipeline, bool indexed, UINT count, UINT instances,
                 UINT first, INT base);
void after_draw(ID3D12GraphicsCommandList* list);

void on_present(ID3D12CommandQueue* queue);

}  // namespace capture::hidden_census
