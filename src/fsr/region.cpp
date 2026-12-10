#include "fsr/region.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <unordered_map>

namespace region {
namespace {

constexpr UINT kMax = D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;

struct List {
    bool active = false;
    UINT width = 0, height = 0;  // taille de l'écran
    float fx = 1, fy = 1;        // réduction appliquée aux cibles courantes
    D3D12_VIEWPORT viewports[kMax]{};
    UINT viewport_count = 0;
    D3D12_RECT scissors[kMax]{};
    UINT scissor_count = 0;
};

thread_local std::unordered_map<const void*, List> t_lists;
std::atomic<float> g_ratio{1.0f};

UINT ceil_div(UINT value, UINT divisor) { return (value + divisor - 1) / divisor; }

// Réduction à appliquer à une cible de cette taille : l'écran divisé par 2^k donne la zone divisée par 2^k.
void factor(const List& list, UINT width, UINT height, float& fx, float& fy) {
    fx = fy = 1;
    if (!list.active || width == 0 || height == 0) {
        return;
    }
    UINT rw, rh;
    render_size(list.width, list.height, rw, rh);
    for (UINT k = 0; k < 8; ++k) {
        const UINT d = 1u << k;
        if (ceil_div(list.width, d) == width && ceil_div(list.height, d) == height) {
            fx = static_cast<float>(ceil_div(rw, d)) / static_cast<float>(width);
            fy = static_cast<float>(ceil_div(rh, d)) / static_cast<float>(height);
            return;
        }
    }
}

D3D12_VIEWPORT scaled(const D3D12_VIEWPORT& v, float fx, float fy) {
    D3D12_VIEWPORT out = v;
    out.TopLeftX *= fx;
    out.TopLeftY *= fy;
    out.Width *= fx;
    out.Height *= fy;
    return out;
}

D3D12_RECT scaled(const D3D12_RECT& r, float fx, float fy, UINT width, UINT height) {
    // Un scissor « sans limite » est d'abord ramené à la cible.
    const LONG right = std::min<LONG>(r.right, static_cast<LONG>(width));
    const LONG bottom = std::min<LONG>(r.bottom, static_cast<LONG>(height));
    return {static_cast<LONG>(std::floor(static_cast<float>(r.left) * fx)),
            static_cast<LONG>(std::floor(static_cast<float>(r.top) * fy)),
            static_cast<LONG>(std::ceil(static_cast<float>(right) * fx)),
            static_cast<LONG>(std::ceil(static_cast<float>(bottom) * fy))};
}

// Taille de la cible courante, nécessaire au scissor.
thread_local std::unordered_map<const void*, std::pair<UINT, UINT>> t_target;

}  // namespace

float ratio_for_mode(int mode) {
    static const float kRatios[] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
    return mode >= 0 && mode < 5 ? kRatios[mode] : 0.0f;
}

std::atomic<bool> g_blocked{false};
void block() { g_blocked = true; }
bool blocked() { return g_blocked.load(); }

void configure(float ratio) { g_ratio = ratio >= 1.0f ? ratio : 1.0f; }
float ratio() { return g_ratio.load(); }
bool enabled() { return g_ratio.load() > 1.0f; }

void render_size(UINT width, UINT height, UINT& render_width, UINT& render_height) {
    const float r = g_ratio.load();
    render_width = std::max<UINT>(1, static_cast<UINT>(std::ceil(static_cast<float>(width) / r)));
    render_height = std::max<UINT>(1, static_cast<UINT>(std::ceil(static_cast<float>(height) / r)));
}

void begin(const void* list, UINT width, UINT height) {
    List& state = t_lists[list];
    state.active = true;
    state.width = width;
    state.height = height;
}

void end(const void* list) {
    const auto found = t_lists.find(list);
    if (found != t_lists.end()) {
        found->second.active = false;
    }
}

void on_reset(const void* list) {
    t_lists.erase(list);
    t_target.erase(list);
}

bool on_targets(const void* list, UINT width, UINT height) {
    List& state = t_lists[list];
    t_target[list] = {width, height};
    float fx, fy;
    factor(state, width, height, fx, fy);
    const bool changed = fx != state.fx || fy != state.fy;
    state.fx = fx;
    state.fy = fy;
    return changed;
}

bool active(const void* list) {
    const auto found = t_lists.find(list);
    return found != t_lists.end() && found->second.active;
}

bool reduced(const void* list) {
    const auto found = t_lists.find(list);
    return found != t_lists.end() && found->second.active && (found->second.fx < 1 || found->second.fy < 1);
}

void scale_viewports(const void* list, UINT count, const D3D12_VIEWPORT* in, D3D12_VIEWPORT* out) {
    List& state = t_lists[list];
    state.viewport_count = (count < kMax ? count : kMax);
    for (UINT i = 0; i < state.viewport_count; ++i) {
        state.viewports[i] = in[i];
        out[i] = scaled(in[i], state.fx, state.fy);
    }
}

void scale_scissors(const void* list, UINT count, const D3D12_RECT* in, D3D12_RECT* out) {
    List& state = t_lists[list];
    const auto target = t_target.find(list);
    const UINT w = target != t_target.end() ? target->second.first : 16384;
    const UINT h = target != t_target.end() ? target->second.second : 16384;
    state.scissor_count = (count < kMax ? count : kMax);
    for (UINT i = 0; i < state.scissor_count; ++i) {
        state.scissors[i] = in[i];
        out[i] = state.fx == 1 && state.fy == 1 ? in[i] : scaled(in[i], state.fx, state.fy, w, h);
    }
}

UINT current_viewports(const void* list, D3D12_VIEWPORT* out) {
    const auto found = t_lists.find(list);
    if (found == t_lists.end()) {
        return 0;
    }
    const List& state = found->second;
    for (UINT i = 0; i < state.viewport_count; ++i) {
        out[i] = scaled(state.viewports[i], state.fx, state.fy);
    }
    return state.viewport_count;
}

UINT current_scissors(const void* list, D3D12_RECT* out) {
    const auto found = t_lists.find(list);
    if (found == t_lists.end()) {
        return 0;
    }
    const List& state = found->second;
    const auto target = t_target.find(list);
    const UINT w = target != t_target.end() ? target->second.first : 16384;
    const UINT h = target != t_target.end() ? target->second.second : 16384;
    for (UINT i = 0; i < state.scissor_count; ++i) {
        out[i] = state.fx == 1 && state.fy == 1 ? state.scissors[i] : scaled(state.scissors[i], state.fx, state.fy, w, h);
    }
    return state.scissor_count;
}

}  // namespace region
