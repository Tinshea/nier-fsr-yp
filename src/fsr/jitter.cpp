#include "fsr/jitter.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <unordered_map>

namespace jitter {
namespace {

struct List {
    D3D12_VIEWPORT viewports[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};  // ceux du jeu
    UINT count = 0;
    bool scene = false;    // les cibles courantes sont une passe de la scène
    bool shifted = false;  // les viewports réellement actifs sont décalés
    bool has_offset = false;
    Offset offset;
};

// Une command list est enregistrée par un seul thread à la fois.
thread_local std::unordered_map<const void*, List> t_lists;
std::atomic<bool> g_enabled{false};
std::atomic<unsigned> g_frame{0};
std::atomic<unsigned> g_phases{kPhases};

float halton(unsigned index, unsigned base) {
    float result = 0;
    float fraction = 1;
    while (index > 0) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

void apply(const List& list, bool shift, D3D12_VIEWPORT* out) {
    std::memcpy(out, list.viewports, list.count * sizeof(D3D12_VIEWPORT));
    for (UINT i = 0; shift && i < list.count; ++i) {
        out[i].TopLeftX += list.offset.x;
        out[i].TopLeftY += list.offset.y;
    }
}

bool wants_shift(const List& list) { return list.scene && list.has_offset && g_enabled.load(); }

}  // namespace

Offset sequence(unsigned index) {
    const unsigned phase = index % g_phases.load() + 1;
    return {halton(phase, 2) - 0.5f, halton(phase, 3) - 0.5f};
}

void set_phases(unsigned count) { g_phases = count ? count : kPhases; }

void set_enabled(bool enabled) { g_enabled = enabled; }

bool enabled() { return g_enabled; }

void on_reset(const void* list) { t_lists.erase(list); }

void on_viewports(const void* list, UINT count, const D3D12_VIEWPORT* viewports, D3D12_VIEWPORT* out) {
    List& state = t_lists[list];
    state.count = std::min<UINT>(count, D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
    std::memcpy(state.viewports, viewports, state.count * sizeof(D3D12_VIEWPORT));
    state.shifted = wants_shift(state);
    apply(state, state.shifted, out);
}

void next_frame() { g_frame.fetch_add(1); }

UINT on_targets(const void* list, bool scene, D3D12_VIEWPORT* out) {
    List& state = t_lists[list];
    state.scene = scene;
    bool moved = false;
    if (scene && g_enabled.load()) {
        const Offset offset = sequence(g_frame.load());
        moved = !state.has_offset || offset.x != state.offset.x || offset.y != state.offset.y;
        state.offset = offset;
        state.has_offset = true;
    }
    const bool shift = wants_shift(state);
    // Le jeu ne redéfinit pas toujours son viewport en changeant de cibles.
    if (state.count == 0 || (shift == state.shifted && !(shift && moved))) {
        return 0;
    }
    state.shifted = shift;
    apply(state, shift, out);
    return state.count;
}

UINT on_scene_copied(const void* list, D3D12_VIEWPORT* out) {
    const auto found = t_lists.find(list);
    if (found == t_lists.end()) {
        return 0;
    }
    List& state = found->second;
    state.scene = false;
    if (!state.shifted) {
        return 0;
    }
    state.shifted = false;
    apply(state, false, out);
    return state.count;
}

Offset current(const void* list) {
    const auto found = t_lists.find(list);
    if (found == t_lists.end() || !found->second.has_offset || !g_enabled.load()) {
        return {};
    }
    return found->second.offset;
}

}  // namespace jitter
