#include "fsr/transparents.h"

#include <atomic>
#include <shared_mutex>
#include <unordered_map>

#include "diag/log.h"

namespace transparents {
namespace {

std::shared_mutex g_mutex;
std::unordered_map<const ID3D12PipelineState*, Kind> g_kinds;
diag::Flag g_pause{L"nier_fsr_p3_pause.flag"};
std::atomic<bool> g_logged{false};

}  // namespace

// Pour comparer avec et sans masque dans un même lancement : tant que le fichier existe, plus de copie de la scène.
bool paused() { return g_pause.read(); }

void on_pipeline(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                 std::uint64_t ps_print) {
    if (!pipeline || ps_print == 0) {
        return;
    }
    Kind kind = Kind::None;
    if (ps_print == kSceneCopy) {
        kind = Kind::SceneCopy;
    } else if (desc.NumRenderTargets >= 1 && desc.RTVFormats[0] == DXGI_FORMAT_R11G11B10_FLOAT &&
               desc.BlendState.RenderTarget[0].BlendEnable != FALSE) {
        kind = Kind::Blend;
    }
    if (kind == Kind::None) {
        return;
    }
    const std::unique_lock lock(g_mutex);
    g_kinds[pipeline] = kind;
    if (kind == Kind::SceneCopy && !g_logged.exchange(true)) {
        diag::log("P3 : copie de la scène reconnue (%016llx)", static_cast<unsigned long long>(ps_print));
    }
}

Kind kind(const ID3D12PipelineState* pipeline) {
    const std::shared_lock lock(g_mutex);
    const auto found = g_kinds.find(pipeline);
    return found == g_kinds.end() ? Kind::None : found->second;
}

}  // namespace transparents
