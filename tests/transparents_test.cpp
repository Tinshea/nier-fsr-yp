// Classement des pipelines pour le masque réactif : copie de la scène, mélange sur la scène, reste.
#include <cstdio>

#include "fsr/transparents.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    transparents::set_enabled(true);
    CHECK(transparents::enabled());
    D3D12_GRAPHICS_PIPELINE_STATE_DESC blend{};
    blend.NumRenderTargets = 1;
    blend.RTVFormats[0] = DXGI_FORMAT_R11G11B10_FLOAT;
    blend.BlendState.RenderTarget[0].BlendEnable = TRUE;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC opaque = blend;
    opaque.BlendState.RenderTarget[0].BlendEnable = FALSE;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC other_format = blend;
    other_format.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;

    const auto* a = reinterpret_cast<const ID3D12PipelineState*>(0x1000);
    const auto* b = reinterpret_cast<const ID3D12PipelineState*>(0x2000);
    const auto* c = reinterpret_cast<const ID3D12PipelineState*>(0x3000);
    const auto* d = reinterpret_cast<const ID3D12PipelineState*>(0x4000);
    const auto* e = reinterpret_cast<const ID3D12PipelineState*>(0x5000);
    transparents::on_pipeline(a, blend, 0x1234);
    transparents::on_pipeline(b, opaque, 0x1234);
    transparents::on_pipeline(c, opaque, transparents::kSceneCopy);
    transparents::on_pipeline(d, other_format, 0x1234);
    transparents::on_pipeline(e, blend, 0);  // pas de pixel shader
    CHECK(transparents::kind(a) == transparents::Kind::Blend);
    CHECK(transparents::kind(b) == transparents::Kind::None);
    CHECK(transparents::kind(c) == transparents::Kind::SceneCopy);
    CHECK(transparents::kind(d) == transparents::Kind::None);
    CHECK(transparents::kind(e) == transparents::Kind::None);
    transparents::set_enabled(false);
    CHECK(!transparents::enabled());
    return 0;
}
