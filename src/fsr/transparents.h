// P3 : repère, parmi les pipelines du jeu, la « copie de la scène » (juste avant les effets transparents) et les
// pipelines qui mélangent leur couleur avec la scène. Le premier mélange après cette copie marque le début des
// transparents. Actif seulement si nier_fsr_p3.flag existe au lancement du jeu.
#pragma once

#include <d3d12.h>

#include <cstdint>

namespace transparents {

enum class Kind { None, SceneCopy, Blend };

// Empreinte du pixel shader de la copie de la scène (voir notes/passes.md).
constexpr std::uint64_t kSceneCopy = 0x5dd069a9c80cedd2ull;

bool enabled();
// Pour les tests : force l'état sans fichier drapeau.
void set_enabled(bool on);
// Vrai tant que nier_fsr_p3_pause.flag existe (lu en cours de partie) : le masque n'est alors pas généré.
bool paused();

// À l'appel de CreateGraphicsPipelineState. `ps_print` : empreinte du pixel shader (0 : pas de pixel shader).
void on_pipeline(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                 std::uint64_t ps_print);
Kind kind(const ID3D12PipelineState* pipeline);

}  // namespace transparents
