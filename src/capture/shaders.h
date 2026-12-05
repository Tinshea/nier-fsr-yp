// Retrouve les shaders du jeu qui écrivent la texture des mouvements, pour lire leur formule.
// Pendant un relevé, chaque shader utilisé dans cette passe est écrit une fois (nier_fsr_shader_*.cso).
#pragma once

#include <d3d12.h>

namespace capture::shaders {

// Retient les shaders des pipelines à une seule cible RGBA8, seuls candidats.
void on_pipeline_created(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);

// Un dessin dans la passe des mouvements utilise `pipeline`.
void write(const ID3D12PipelineState* pipeline);

}  // namespace capture::shaders
