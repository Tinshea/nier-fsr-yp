#include "fsr/compute_region.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

#include "diag/log.h"
#include "fsr/region.h"

namespace compute_region {
namespace {

struct Known {
    UINT64 hash;  // FNV-1a du code (comme capture/inventory)
    UINT group_x, group_y;
    const char* name;
};
constexpr Known kKnown[] = {
    {0x11e6397451c64d43ull, 32, 18, "volumes de lumière les plus proches"},
    {0x3d6ebaa85147b6efull, 32, 30, "lumières par tuile"},
};

std::shared_mutex g_mutex;
std::unordered_map<const void*, const Known*> g_pipelines;
std::atomic<unsigned> g_reduced{0};
diag::Flag g_full{L"nier_fsr_fullcompute.flag"};

UINT64 fnv(const D3D12_SHADER_BYTECODE& code) {
    const auto* bytes = static_cast<const unsigned char*>(code.pShaderBytecode);
    UINT64 hash = 1469598103934665603ull;
    for (SIZE_T i = 0; i < code.BytecodeLength; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

}  // namespace

void on_pipeline(const void* pipeline, const D3D12_SHADER_BYTECODE& cs) {
    if (!pipeline || !cs.pShaderBytecode || !cs.BytecodeLength) return;
    const UINT64 hash = fnv(cs);
    for (const Known& known : kKnown) {
        if (known.hash == hash) {
            const std::unique_lock lock(g_mutex);
            g_pipelines[pipeline] = &known;
            diag::log("calcul du jeu reconnu : %s (%016llx)", known.name, static_cast<unsigned long long>(hash));
        }
    }
}

void adjust(const void* list, const void* pipeline, UINT& x, UINT& y) {
    // Ces deux calculs lisent la profondeur de la scène : ils viennent toujours après la pré-passe, dans la zone.
    (void)list;
    if (!pipeline || !region::enabled() || region::ratio() <= 1.0f) return;
    const Known* known = nullptr;
    {
        const std::shared_lock lock(g_mutex);
        const auto found = g_pipelines.find(pipeline);
        if (found == g_pipelines.end()) return;
        known = found->second;
    }
    if (g_full.read()) return;
    // Seulement le lancement sur tout l'écran, tel que le jeu le fait.
    const UINT width = x * known->group_x, height = y * known->group_y;
    UINT render_width = 0, render_height = 0;
    region::render_size(width, height, render_width, render_height);
    if (!render_width || !render_height || render_width >= width) return;
    const UINT new_x = (render_width + known->group_x - 1) / known->group_x;
    const UINT new_y = (render_height + known->group_y - 1) / known->group_y;
    if (g_reduced.fetch_add(1) == 0) {
        diag::log("calcul du jeu réduit à la zone de rendu : %s, %ux%u groupes au lieu de %ux%u", known->name, new_x,
                  new_y, x, y);
    }
    x = new_x < x ? new_x : x;
    y = new_y < y ? new_y : y;
}

}  // namespace compute_region
