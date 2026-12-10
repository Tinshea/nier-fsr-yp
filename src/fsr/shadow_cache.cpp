#include "fsr/shadow_cache.h"

#include <atomic>
#include <unordered_map>

#include "diag/log.h"

namespace shadow_cache {
namespace {

diag::Flag g_flag{L"nier_fsr_shadowcache.flag"};
std::atomic<bool> g_enabled{false};

std::atomic<ID3D12Resource*> g_color{nullptr};  // texture des ombres reconnue
std::atomic<ID3D12Resource*> g_depth{nullptr};
std::atomic<UINT> g_size{0};

std::atomic<bool> g_skip{false};       // l'image en cours saute la cascade lointaine
std::atomic<bool> g_far_drawn{false};  // la cascade lointaine a été dessinée dans l'image en cours
std::atomic<unsigned> g_skipped_frames{0};
std::atomic<unsigned> g_skipped_draws{0};

struct List {
    bool atlas = false;
    bool far_quarter = false;
};
thread_local std::unordered_map<const void*, List> t_lists;

bool is_atlas(ID3D12Resource* color, ID3D12Resource* depth, UINT& size) {
    if (!color || !depth) {
        return false;
    }
    const D3D12_RESOURCE_DESC c = color->GetDesc();
    const D3D12_RESOURCE_DESC d = depth->GetDesc();
    if (c.Format != DXGI_FORMAT_R32_FLOAT || d.Format != DXGI_FORMAT_R32_TYPELESS || c.Width != c.Height ||
        c.Width < 2048 || d.Width != c.Width || d.Height != c.Height) {
        return false;
    }
    size = static_cast<UINT>(c.Width);
    return true;
}

}  // namespace

bool enabled() { return g_enabled.load(std::memory_order_relaxed); }

void on_present() {
    const bool wanted = g_flag.read();
    if (wanted != g_enabled.exchange(wanted)) {
        diag::log("ombres : cascade lointaine %s", wanted ? "une image sur deux (essai)" : "à chaque image");
    }
    const bool drawn = g_far_drawn.exchange(false);
    // Une image sans cascade lointaine seulement après une image qui l'a dessinée : jamais deux de suite, et la
    // première image après un changement de lieu ou d'option la dessine.
    const bool skip = wanted && drawn && g_color.load() != nullptr;
    g_skip = skip;
    if (skip) {
        ++g_skipped_frames;
    }
}

void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth) {
    if (!enabled()) {
        return;
    }
    UINT size = 0;
    List& state = t_lists[list];
    state.atlas = is_atlas(color, depth, size);
    state.far_quarter = false;
    if (state.atlas) {
        if (g_color.exchange(color) != color) {
            g_depth = depth;
            g_size = size;
            diag::log("ombres : texture des cascades reconnue (%ux%u)", size, size);
        }
    }
}

void on_viewport(const void* list, const D3D12_VIEWPORT& viewport) {
    if (!enabled()) {
        return;
    }
    const auto found = t_lists.find(list);
    if (found == t_lists.end() || !found->second.atlas) {
        return;
    }
    const float half = static_cast<float>(g_size.load()) / 2.0f;
    found->second.far_quarter = viewport.TopLeftX == half && viewport.TopLeftY == half && viewport.Width == half &&
                        viewport.Height == half;
}

bool skip_draw(const void* list) {
    if (!enabled()) {
        return false;
    }
    const auto found = t_lists.find(list);
    if (found == t_lists.end() || !found->second.far_quarter) {
        return false;
    }
    if (g_skip.load(std::memory_order_relaxed)) {
        ++g_skipped_draws;
        return true;
    }
    g_far_drawn.store(true, std::memory_order_relaxed);
    return false;
}

unsigned clear_rects(ID3D12Resource* resource, UINT count, D3D12_RECT (&rects)[3]) {
    if (!enabled() || count != 0 || !resource || !g_skip.load(std::memory_order_relaxed) ||
        (resource != g_color.load() && resource != g_depth.load())) {
        return 0;
    }
    const LONG size = static_cast<LONG>(g_size.load());
    const LONG half = size / 2;
    rects[0] = {0, 0, half, half};
    rects[1] = {half, 0, size, half};
    rects[2] = {0, half, half, size};
    return 3;
}

void on_list_reset(const void* list) { t_lists.erase(list); }

Counts take() { return {g_skipped_frames.exchange(0), g_skipped_draws.exchange(0)}; }

}  // namespace shadow_cache
