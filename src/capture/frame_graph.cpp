#include "capture/frame_graph.h"
#include "capture/pipeline_clock.h"
#if NIER_FSR_BENCH
#include "bench/gpu_gaps.h"
#include "bench/metrics.h"
#endif

#include "camera/camera.h"
#include "capture/constants.h"
#include "capture/dump.h"
#include "capture/inventory.h"
#include "capture/pass_cost.h"
#include "capture/pass_swap.h"
#include "capture/hidden_census.h"
#include "capture/shadow_census.h"
#include "capture/passtime.h"
#include "capture/pipeline_copy.h"
#include "capture/shader_patch.h"
#include "capture/shaders.h"
#include "fsr/compute_region.h"
#include "fsr/control.h"
#include "fsr/framegen.h"
#include "fsr/hidden_skip.h"
#include "fsr/shadow_once.h"
#include "fsr/jitter.h"
#include "fsr/list_hooks.h"
#include "fsr/blur_force.h"
#include "fsr/shadow_cache.h"
#include "fsr/shadow_trim.h"
#include "fsr/region.h"
#include "fsr/transparents.h"
#include "fsr/upscaler.h"
#include "fsr/mip_bias.h"
#include "menu/menu.h"
#include "view/debug_view.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <thread>
#include <cmath>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "diag/log.h"
#include "diag/file_watch.h"
#include "diag/hook_cost.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace capture {
namespace {

namespace slot = hooks::slot;

// Présentations suivies après le début de l'écriture : les images 1 et 2 sont complètes.
constexpr int kCapturedFrames = 3;

// Images attendues avant de lire les copies : la carte graphique a alors terminé.
constexpr int kReadbackDelay = 20;

struct Texture {
    std::string name;  // "T012 2560x1440 R11G11B10F"
    D3D12_RESOURCE_DESC desc{};
    dump::Role role = dump::Role::None;
    ID3D12Resource* paired_depth = nullptr;  // profondeur liée à la passe qui écrit le R32F
};

std::shared_mutex g_registry_mutex;
std::unordered_map<const void*, Texture> g_resources;
ID3D12Device* g_device = nullptr;
ID3D12CommandQueue* g_queue = nullptr;  // celle de la swap chain
std::atomic<const void*> g_main_depth{nullptr};  // profondeur de la pré-passe de la scène
// Command list de ce thread dont les cibles sont la pré-passe de profondeur.
thread_local const void* t_prepass_list = nullptr;
// Lecture de la caméra pendant la pré-passe : tentatives, mémoire introuvable, contenu refusé.
std::atomic<unsigned> g_camera_reads{0};
std::atomic<unsigned> g_camera_at_dispatch{0};  // dont : lue au dispatch, jamais rebranchée pendant la pré-passe
std::atomic<unsigned> g_camera_unreadable{0};
std::atomic<unsigned> g_camera_rejected{0};
// Aucune pré-passe reconnue sur toute une période : on note ce que le jeu branche avec une profondeur.
std::atomic<bool> g_search{false};
std::mutex g_search_mutex;
std::set<std::string> g_search_found;
UINT g_width = 0;  // taille de la swap chain
UINT g_height = 0;
int g_readback_wait = 0;
std::unordered_map<SIZE_T, const void*> g_views;           // descripteur RTV/DSV -> ressource
int g_next_resource = 0;
UINT g_rtv_increment = 0;

enum class State { Idle, Armed, Writing };
std::atomic<State> g_state{State::Idle};
std::atomic<bool> g_passtime_on{false};  // nier_fsr_passtime.flag présent au début du relevé
std::atomic<int> g_frame_number{0};  // image relevée en cours d'enregistrement

// Contenu d'une command list pendant une capture.
struct ListLog {
    std::vector<std::string> lines;
    std::string pass;
    unsigned draws = 0;
    unsigned dispatches = 0;
    unsigned indirect = 0;
    inventory::Pass inventory;  // ce que le jeu a demandé pour la passe en cours
    std::string last_mark;      // dernière étiquette d'horodatage posée sur cette liste (temps par passe)
};

std::mutex g_lists_mutex;
std::unordered_map<const void*, ListLog> g_lists;
std::string g_report;
int g_frames_left = 0;
int g_capture_index = 0;

std::string text(const char* format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

const char* format_name(DXGI_FORMAT format) {
    switch (static_cast<int>(format)) {
        case 10: return "RGBA16F";
        case 11: return "RGBA16_UNORM";
        case 16: return "RG32F";
        case 19: return "R32G8X24";
        case 24: return "RGB10A2";
        case 26: return "R11G11B10F";
        case 27: return "RGBA8_TYPELESS";
        case 28: return "RGBA8";
        case 29: return "RGBA8_SRGB";
        case 34: return "RG16F";
        case 35: return "RG16_UNORM";
        case 37: return "RG16_SNORM";
        case 39: return "R32_TYPELESS";
        case 40: return "D32F";
        case 41: return "R32F";
        case 44: return "R24G8_TYPELESS";
        case 45: return "D24S8";
        case 54: return "R16F";
        case 61: return "R8";
        case 87: return "BGRA8";
        default: return nullptr;
    }
}

std::string describe_desc(const D3D12_RESOURCE_DESC& desc) {
    const char* name = format_name(desc.Format);
    return text("%llux%u %s", desc.Width, desc.Height,
                name ? name : text("format%d", static_cast<int>(desc.Format)).c_str());
}

std::string resource_name(const void* resource) {
    if (resource == nullptr) {
        return "-";
    }
    const std::shared_lock lock(g_registry_mutex);
    const auto found = g_resources.find(resource);
    return found == g_resources.end() ? text("autre(%p)", resource) : found->second.name;
}

const void* view_resource(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    const std::shared_lock lock(g_registry_mutex);
    const auto found = g_views.find(handle.ptr);
    return found == g_views.end() ? nullptr : found->second;
}

std::string view_name(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    const void* resource = view_resource(handle);
    return resource ? resource_name(resource) : "vue inconnue";
}

// ---- reconnaissance des textures par leur usage (constaté sur les relevés de NieR)

bool full_size(const D3D12_RESOURCE_DESC& desc) { return desc.Width == g_width && desc.Height == g_height; }

void set_role(const void* resource, dump::Role role, const char* reason) {
    const std::unique_lock lock(g_registry_mutex);
    const auto found = g_resources.find(resource);
    if (found != g_resources.end() && found->second.role != role) {
        found->second.role = role;
        diag::log("rôle %s : %s (%s)", dump::role_name(role), found->second.name.c_str(), reason);
    }
}

// Vitesse : effacée à (0.5, 0.5, 0, 0). Scène : R11G11B10F plein écran effacée à (0, 0, 0, 1).
void classify_clear(const void* resource, const FLOAT* color) {
    D3D12_RESOURCE_DESC desc{};
    {
        const std::shared_lock lock(g_registry_mutex);
        const auto found = g_resources.find(resource);
        if (found == g_resources.end() || found->second.role != dump::Role::None) {
            return;
        }
        desc = found->second.desc;
    }
    // Le jeu n'efface pas à 0.5 exactement : on tolère l'écart d'un niveau sur 255.
    const auto near_to = [](float value, float target) { return value > target - 0.005f && value < target + 0.005f; };
    if (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM && near_to(color[0], 0.5f) && near_to(color[1], 0.5f) &&
        color[2] == 0.0f && color[3] == 0.0f) {
        diag::log("effacement de vitesse : %.6f %.6f", color[0], color[1]);
        set_role(resource, dump::Role::Velocity, "effacée au neutre");
    } else if (desc.Format == DXGI_FORMAT_R11G11B10_FLOAT && full_size(desc) && color[0] == 0.0f &&
               color[1] == 0.0f && color[2] == 0.0f && color[3] == 1.0f) {
        set_role(resource, dump::Role::Scene, "effacée à 0 0 0 1");
    }
}

// Pré-passe de profondeur : cible R32F plein écran liée à une profondeur.
void classify_targets(const void* color, const void* depth) {
    bool matches = false;
    {
        const std::shared_lock lock(g_registry_mutex);
        const auto c = g_resources.find(color);
        const auto d = g_resources.find(depth);
        matches = c != g_resources.end() && d != g_resources.end() && c->second.desc.Format == DXGI_FORMAT_R32_FLOAT &&
                  full_size(c->second.desc) && full_size(d->second.desc) && c->second.paired_depth != depth;
    }
    if (matches) {
        set_role(color, dump::Role::LinearDepth, "pré-passe de profondeur");
        const std::unique_lock lock(g_registry_mutex);
        g_resources[color].paired_depth = static_cast<ID3D12Resource*>(const_cast<void*>(depth));
    }
}

bool is_prepass(const void* color, const void* depth) {
    const std::shared_lock lock(g_registry_mutex);
    const auto found = g_resources.find(color);
    return depth && found != g_resources.end() && found->second.role == dump::Role::LinearDepth &&
           found->second.paired_depth == depth;
}

// Passe de géométrie de la scène : la couleur de scène avec la profondeur de la pré-passe.
// Une cible HDR plein écran jamais effacée mais dessinée avec la profondeur de la scène devient aussi la scène : la
// composition du brouillard de la Ville inondée écrit dans une troisième texture (T178) où le jeu dessine ensuite
// les transparents. Sans ça, FSR agrandissait l'image sous le brouillard et le bloom lisait T178 non agrandie
// (rectangle de la zone de rendu, b4_s34 et b4_s35).
bool is_scene(const void* color, const void* depth) {
    if (depth == nullptr || depth != g_main_depth.load(std::memory_order_relaxed)) {
        return false;
    }
    {
        const std::shared_lock lock(g_registry_mutex);
        const auto found = g_resources.find(color);
        if (found == g_resources.end()) {
            return false;
        }
        if (found->second.role == dump::Role::Scene) {
            return true;
        }
        if (found->second.role != dump::Role::None || found->second.desc.Format != DXGI_FORMAT_R11G11B10_FLOAT ||
            !full_size(found->second.desc)) {
            return false;
        }
    }
    set_role(color, dump::Role::Scene, "dessinée avec la profondeur de la scène");
    return true;
}

// Éclairage de la peau (voir jitter::is_skin_light).
bool is_skin_light(const void* color, const void* depth) {
    const std::shared_lock lock(g_registry_mutex);
    const auto c = g_resources.find(color);
    const auto d = g_resources.find(depth);
    return c != g_resources.end() && d != g_resources.end() &&
           jitter::is_skin_light(depth, g_main_depth.load(std::memory_order_relaxed),
                                 c->second.role == dump::Role::None &&
                                     c->second.desc.Format == DXGI_FORMAT_R11G11B10_FLOAT && full_size(c->second.desc),
                                 full_size(d->second.desc));
}

bool is_scene_color(const void* color) {
    const std::shared_lock lock(g_registry_mutex);
    const auto found = g_resources.find(color);
    return found != g_resources.end() && found->second.role == dump::Role::Scene;
}

bool recording() { return g_state.load(std::memory_order_relaxed) != State::Idle; }

void flush_pass(ListLog& list) {
    if (list.draws || list.dispatches || list.indirect) {
        list.lines.push_back(text("      -> %u dessins, %u dispatch, %u indirects", list.draws, list.dispatches,
                                  list.indirect));
    }
    list.draws = list.dispatches = list.indirect = 0;
}

template <typename Action>
void with_list(const void* object, Action action) {
    const std::lock_guard lock(g_lists_mutex);
    action(g_lists[object]);
}

void add_line(const void* object, std::string line) {
    with_list(object, [&](ListLog& list) {
        flush_pass(list);
        list.lines.push_back(std::move(line));
    });
}

// Nom pour l'inventaire : seules les textures écrites par la carte graphique et le back buffer sont suivies.
std::string tracked_name(const void* resource) {
    const std::shared_lock lock(g_registry_mutex);
    const auto found = g_resources.find(resource);
    return found == g_resources.end() ? std::string() : found->second.name;
}

// Un dessin ou un calcul du jeu, pendant la première image du relevé.
void note_inventory(const ID3D12GraphicsCommandList* self, bool compute) {
    if (!inventory::active() || g_frame_number.load() != 1 || list_state::ours_active()) {
        return;
    }
    inventory::Pass pass;
    with_list(self, [&](ListLog& list) { pass = list.inventory; });
    inventory::draw(self, pass, compute);
    if (g_passtime_on.load()) {
        // Un horodatage à chaque changement de cibles ou de shader (voir capture/passtime.h).
        const std::string label = (compute ? std::string("calcul") : pass.targets + " | " + pass.depth) + " | " +
                                  inventory::label(list_state::current_pipeline(self));
        bool changed = false;
        with_list(self, [&](ListLog& list) {
            changed = list.last_mark != label;
            list.last_mark = label;
        });
        if (changed) {
            passtime::mark(const_cast<ID3D12GraphicsCommandList*>(self), label);
        }
    }
}

// ---------------------------------------------------------------- command list

using RootCbvFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandAllocator*,
                                            ID3D12PipelineState*);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, UINT);
using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, INT, UINT);
using DispatchFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT);
using CopyTextureFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, const D3D12_TEXTURE_COPY_LOCATION*, UINT,
                                               UINT, UINT, const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*);
using CopyBufferFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12Resource*, UINT64, ID3D12Resource*,
                                              UINT64, UINT64);
using CopyResourceFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*);
using ResolveFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12Resource*, UINT, ID3D12Resource*, UINT,
                                           DXGI_FORMAT);
using ViewportsFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_VIEWPORT*);
using ScissorFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RECT*);
using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using SetTargetsFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*,
                                              BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE*);
using ClearDepthFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE,
                                              D3D12_CLEAR_FLAGS, FLOAT, UINT8, UINT, const D3D12_RECT*);
using ClearTargetFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT*,
                                               UINT, const D3D12_RECT*);
using BeginEventFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const void*, UINT);
using IndirectFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandSignature*, UINT,
                                            ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);

#define ORIGINAL(type, index) hooks::original_cached<type>(self, index)

HRESULT STDMETHODCALLTYPE reset_hook(ID3D12GraphicsCommandList* self, ID3D12CommandAllocator* allocator,
                                     ID3D12PipelineState* state) {
    diag::hook_cost::Scope cost;
    if (recording()) {
        with_list(self, [](ListLog& list) { list = ListLog{}; });
        if (g_passtime_on.load()) {
            passtime::on_reset(self);
        }
    }
    jitter::on_reset(self);
    region::on_reset(self);
    list_state::on_list_reset(self);
    list_state::on_reset(self, state);
    fsr_control::on_reset(self);
    shadow_cache::on_list_reset(self);
    if (pass_cost::running()) {
        pass_cost::on_list_reset(self);
    }
    shadow_census::on_list_reset(self);
    if (hidden_census::busy()) {
        hidden_census::on_list_reset(self);
    }
    shadow_trim::on_list_reset(self);
    hidden_skip::on_list_reset(self);
    shadow_once::on_list_reset(self);
    cost.stop();
    return ORIGINAL(ResetFn, slot::kListReset)(self, allocator, state);
}

// Pendant un relevé : garde les shaders des dessins faits dans la texture des mouvements.
thread_local const void* t_velocity_list = nullptr;

void note_shader(ID3D12GraphicsCommandList* self) {
    if (recording() && t_velocity_list == self) {
        shaders::write(list_state::current_pipeline(self));
    }
}

// Mesure du coût des ombres (pass_cost) : dessin sauté, ou réduit à un pixel.
template <class Draw>
void draw_measured(ID3D12GraphicsCommandList* list, uint64_t indices, const Draw& draw) {
    D3D12_RECT rect{};
    switch (pass_cost::running() ? pass_cost::shadow_draw(list, indices, rect) : pass_cost::Shadow::Draw) {
        case pass_cost::Shadow::Skip:
            return;
        case pass_cost::Shadow::Point: {
            const D3D12_RECT point{0, 0, 1, 1};
            hooks::original_cached<ScissorFn>(list, slot::kListRSSetScissorRects)(list, 1, &point);
            draw();
            hooks::original_cached<ScissorFn>(list, slot::kListRSSetScissorRects)(list, 1, &rect);
            return;
        }
        case pass_cost::Shadow::Draw:
            draw();
    }
}

// Dessin ou calcul du jeu écarté par un outil de mesure. Jamais les nôtres : pendant FSR, le pipeline suivi reste le
// dernier du jeu, et l'écarter sautait FSR avec lui (b4_s59).
bool left_out(const ID3D12PipelineState* pipeline) {
    if (list_state::ours_active()) return false;
    return inventory::skipped(pipeline) || pass_cost::skip(pipeline);
}

void STDMETHODCALLTYPE draw_hook(ID3D12GraphicsCommandList* self, UINT a, UINT b, UINT c, UINT d) {
    diag::hook_cost::Scope cost;
    if (shadow_census::enabled()) {
        shadow_census::on_draw(self, list_state::current_pipeline(self), false, a, b, 0, static_cast<INT>(c));
    }
    ID3D12PipelineState* const pipeline = list_state::current_pipeline(self);
    if (left_out(pipeline) || shadow_cache::skip_draw(self)) {
        return;
    }
    list_state::choose_pipeline(self);
    fsr_control::on_draw(self, pipeline);
    if (recording()) {
        with_list(self, [](ListLog& list) { ++list.draws; });
        note_shader(self);
        note_inventory(self, false);
    }
    cost.stop();
    const bool counted = hidden_census::busy();
    if (counted) {
        hidden_census::before_draw(self, list_state::current_pipeline(self), false, a, b, 0, static_cast<INT>(c));
    }
    draw_measured(self, static_cast<uint64_t>(a) * b,
                  [&] { ORIGINAL(DrawFn, slot::kListDrawInstanced)(self, a, b, c, d); });
    if (counted) {
        hidden_census::after_draw(self);
    }
}

using VertexBuffersFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT,
                                                 const D3D12_VERTEX_BUFFER_VIEW*);
using IndexBufferFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, const D3D12_INDEX_BUFFER_VIEW*);

void STDMETHODCALLTYPE draw_indexed_hook(ID3D12GraphicsCommandList* self, UINT a, UINT b, UINT c, INT d, UINT e) {
    diag::hook_cost::Scope cost;
    if (shadow_census::enabled()) {
        shadow_census::on_draw(self, list_state::current_pipeline(self), true, a, b, c, d);
    }
    const bool counted = hidden_census::busy();
    ID3D12PipelineState* const pipeline = list_state::current_pipeline(self);
    shadow_trim::Swap swap;
    if (left_out(pipeline) || shadow_cache::skip_draw(self) ||
        (shadow_trim::ready() && shadow_trim::skip_draw(self, pipeline, a, b, c, d, counted ? nullptr : &swap))) {
        return;
    }
    list_state::choose_pipeline(self);
    fsr_control::on_draw(self, pipeline);
    if (recording()) {
        with_list(self, [](ListLog& list) { ++list.draws; });
        note_shader(self);
        note_inventory(self, false);
    }
    if (!counted && hidden_skip::active()) {
        hidden_skip::before_draw(self, list_state::current_pipeline(self), a, b, c, d);
    }
    cost.stop();
    if (counted) {
        hidden_census::before_draw(self, list_state::current_pipeline(self), true, a, b, c, d);
    }
    draw_measured(self, static_cast<uint64_t>(a) * b, [&] {
        const auto draw = ORIGINAL(DrawIndexedFn, slot::kListDrawIndexedInstanced);
        if (swap.count == 0) {
            draw(self, a, b, c, d, e);
            return;
        }
        const auto set_vertices = ORIGINAL(VertexBuffersFn, slot::kListIASetVertexBuffers);
        const auto set_indices = ORIGINAL(IndexBufferFn, slot::kListIASetIndexBuffer);
        set_vertices(self, swap.slot, 1, &swap.vertices);
        set_indices(self, &swap.indices);
        draw(self, swap.count, b, 0, 0, e);
        set_vertices(self, swap.slot, 1, &swap.game_vertices);
        set_indices(self, &swap.game_indices);
    });
    if (counted) {
        hidden_census::after_draw(self);
    }
    shadow_trim::after_draw(self);
    hidden_skip::after_draw(self);
}

// Le moteur peut brancher la caméra avant les cibles de la pré-passe et ne pas la rebrancher ensuite (liste reprise,
// scènes chargées) : au calcul lui-même, on relit le paramètre 0 réellement branché.
void read_camera_at_dispatch(ID3D12GraphicsCommandList* self) {
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    list_state::for_each_root(self, list_state::kCompute, [&](const list_state::Param& param) {
        if (param.root == 0 && param.kind == list_state::Kind::Cbv) {
            address = param.value;
        }
    });
    unsigned char bytes[sizeof(camera::Block)];
    camera::Block block;
    if (address && constants::read(address, bytes, sizeof(bytes)) && camera::parse(bytes, sizeof(bytes), block)) {
        camera::submit(block);
        shadow_census::on_camera(block);
        ++g_camera_at_dispatch;
    }
}

using ComputePipelineFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*,
                                                      REFIID, void**);

HRESULT STDMETHODCALLTYPE compute_pipeline_hook(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc,
                                                REFIID riid, void** pipeline) {
    const HRESULT result = compute_region::create_pipeline(
        self, desc, riid, pipeline,
        hooks::original_of<ComputePipelineFn>(self, slot::kDeviceCreateComputePipelineState));
    if (SUCCEEDED(result) && desc && pipeline) {
        pass_cost::on_pipeline(*pipeline, shader_patch::fingerprint(desc->CS.pShaderBytecode, desc->CS.BytecodeLength));
    }
    return result;
}

void STDMETHODCALLTYPE dispatch_hook(ID3D12GraphicsCommandList* self, UINT x, UINT y, UINT z) {
    diag::hook_cost::Scope cost;
    if (left_out(list_state::current_pipeline(self))) {
        return;
    }
    if (t_prepass_list == self && !list_state::ours_active()) {
        read_camera_at_dispatch(self);
    }
    if (recording()) {
        with_list(self, [](ListLog& list) { ++list.dispatches; });
        note_inventory(self, true);
    }
    ID3D12PipelineState* version = nullptr;
    if (!list_state::ours_active()) {
        version = compute_region::adjust(list_state::current_pipeline(self), x, y);
    }
    cost.stop();
    if (version) {
        // Version corrigée pour ce seul calcul, puis le pipeline du jeu est remis.
        const auto bind = list_state::original_calls(self).pipeline;
        bind(self, version);
        ORIGINAL(DispatchFn, slot::kListDispatch)(self, x, y, z);
        bind(self, list_state::current_pipeline(self));
        return;
    }
    ORIGINAL(DispatchFn, slot::kListDispatch)(self, x, y, z);
}

void STDMETHODCALLTYPE indirect_hook(ID3D12GraphicsCommandList* self, ID3D12CommandSignature* signature, UINT count,
                                     ID3D12Resource* arguments, UINT64 offset, ID3D12Resource* counter,
                                     UINT64 counter_offset) {
    diag::hook_cost::Scope cost;
    if (recording()) {
        with_list(self, [](ListLog& list) { ++list.indirect; });
        note_inventory(self, false);
    }
    cost.stop();
    ORIGINAL(IndirectFn, slot::kListExecuteIndirect)(self, signature, count, arguments, offset, counter,
                                                     counter_offset);
}

void STDMETHODCALLTYPE copy_texture_hook(ID3D12GraphicsCommandList* self, const D3D12_TEXTURE_COPY_LOCATION* target,
                                         UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* source,
                                         const D3D12_BOX* box) {
    diag::hook_cost::Scope cost;
    if (recording() && target && source) {
        // Les envois de textures du jeu (tampon -> texture non suivie) ne sont pas utiles ici.
        const std::string from = resource_name(source->pResource);
        const std::string to = resource_name(target->pResource);
        if (from[0] == 'T' || to[0] == 'T') {
            add_line(self, "    copie région " + from + " => " + to);
        }
    }
    cost.stop();
    ORIGINAL(CopyTextureFn, slot::kListCopyTextureRegion)(self, target, x, y, z, source, box);
    if (source && is_scene_color(source->pResource)) {
        D3D12_VIEWPORT adjusted[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
        if (const UINT count = jitter::on_scene_copied(self, adjusted)) {
            ORIGINAL(ViewportsFn, slot::kListRSSetViewports)(self, count, adjusted);
            if (recording()) {
                add_line(self, text("      redéfini %.4f,%.4f après copie de la scène", adjusted[0].TopLeftX,
                                    adjusted[0].TopLeftY));
            }
        }
    }
}

void STDMETHODCALLTYPE copy_resource_hook(ID3D12GraphicsCommandList* self, ID3D12Resource* target,
                                          ID3D12Resource* source) {
    diag::hook_cost::Scope cost;
    shadow_trim::on_copy(target, 0, 0);
    if (recording()) {
        add_line(self, "    copie " + resource_name(source) + " => " + resource_name(target));
    }
    cost.stop();
    ORIGINAL(CopyResourceFn, slot::kListCopyResource)(self, target, source);
}

void STDMETHODCALLTYPE resolve_hook(ID3D12GraphicsCommandList* self, ID3D12Resource* target, UINT target_index,
                                    ID3D12Resource* source, UINT source_index, DXGI_FORMAT format) {
    diag::hook_cost::Scope cost;
    if (recording()) {
        add_line(self, "    resolve " + resource_name(source) + " => " + resource_name(target));
    }
    cost.stop();
    ORIGINAL(ResolveFn, slot::kListResolveSubresource)(self, target, target_index, source, source_index, format);
}

void STDMETHODCALLTYPE viewports_hook(ID3D12GraphicsCommandList* self, UINT count, const D3D12_VIEWPORT* viewports) {
    diag::hook_cost::Scope cost;
    if (count && viewports) {
        shadow_cache::on_viewport(self, viewports[0]);
        shadow_census::on_viewport(self, viewports[0]);
        shadow_trim::on_viewport(self, viewports[0]);
        if (pass_cost::running()) {
            pass_cost::on_viewport(self, viewports[0]);
        }
    }
    if (recording() && count && viewports) {
        const D3D12_VIEWPORT& v = viewports[0];
        add_line(self, text("      viewport %.2f,%.2f %.2fx%.2f", v.TopLeftX, v.TopLeftY, v.Width, v.Height));
        with_list(self, [&](ListLog& list) { list.inventory.viewport = v; });
    }
    D3D12_VIEWPORT adjusted[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3D12_VIEWPORT reduced[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    if (viewports && count && count <= D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
        if (region::enabled()) {
            region::scale_viewports(self, count, viewports, reduced);
            viewports = reduced;
        }
        jitter::on_viewports(self, count, viewports, adjusted);
        viewports = adjusted;
        if (recording()) {
            add_line(self, text("      envoyé %.4f,%.4f", adjusted[0].TopLeftX, adjusted[0].TopLeftY));
        }
    }
    cost.stop();
    ORIGINAL(ViewportsFn, slot::kListRSSetViewports)(self, count, viewports);
}

void STDMETHODCALLTYPE scissor_hook(ID3D12GraphicsCommandList* self, UINT count, const D3D12_RECT* rects) {
    diag::hook_cost::Scope cost;
    if (recording() && count && rects) {
        const D3D12_RECT& r = rects[0];
        add_line(self, text("      scissor %ld,%ld %ld,%ld", r.left, r.top, r.right, r.bottom));
        with_list(self, [&](ListLog& list) { list.inventory.scissor = r; });
    }
    D3D12_RECT reduced[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    if (region::enabled() && rects && count && count <= D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
        region::scale_scissors(self, count, rects, reduced);
        rects = reduced;
    }
    if (pass_cost::running() && count && rects) {
        pass_cost::on_scissor(self, rects[0]);
    }
    cost.stop();
    ORIGINAL(ScissorFn, slot::kListRSSetScissorRects)(self, count, rects);
}

void STDMETHODCALLTYPE copy_buffer_hook(ID3D12GraphicsCommandList* self, ID3D12Resource* target, UINT64 target_offset,
                                        ID3D12Resource* source, UINT64 source_offset, UINT64 size) {
    diag::hook_cost::Scope cost;
    shadow_trim::on_copy(target, target_offset, size);
    if (inventory::active() && target && source) {
        inventory::on_copy(target->GetGPUVirtualAddress() + target_offset,
                           source->GetGPUVirtualAddress() + source_offset, size);
    }
    cost.stop();
    ORIGINAL(CopyBufferFn, slot::kListCopyBufferRegion)(self, target, target_offset, source, source_offset, size);
}

void copy_finished_targets(ID3D12GraphicsCommandList* self, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    const dump::Calls calls{ORIGINAL(BarrierFn, slot::kListResourceBarrier),
                            ORIGINAL(CopyTextureFn, slot::kListCopyTextureRegion)};
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& b = barriers[i];
        if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Flags != D3D12_RESOURCE_BARRIER_FLAG_NONE ||
            b.Transition.StateBefore != D3D12_RESOURCE_STATE_RENDER_TARGET) {
            continue;
        }
        dump::Role role = dump::Role::None;
        ID3D12Resource* depth = nullptr;
        {
            const std::shared_lock lock(g_registry_mutex);
            const auto found = g_resources.find(b.Transition.pResource);
            if (found != g_resources.end()) {
                role = found->second.role;
                depth = found->second.paired_depth;
            }
        }
        if (role == dump::Role::None) {
            continue;
        }
        add_line(self, std::string("    copie vers le disque : ") + dump::role_name(role));
        const int frame = g_frame_number.load();
        dump::copy_texture(self, calls, role, b.Transition.pResource, b.Transition.StateAfter, frame);
        // Sur les relevés, la profondeur D24S8 n'a aucune transition : elle reste en DEPTH_WRITE.
        if (role == dump::Role::LinearDepth && depth) {
            dump::copy_texture(self, calls, dump::Role::Depth, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, frame);
        }
    }
}

// Copie la profondeur pour la vue de contrôle quand la pré-passe se termine.
void copy_for_view(ID3D12GraphicsCommandList* self, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& b = barriers[i];
        if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Flags != D3D12_RESOURCE_BARRIER_FLAG_NONE ||
            b.Transition.StateBefore != D3D12_RESOURCE_STATE_RENDER_TARGET) {
            continue;
        }
        ID3D12Resource* depth = nullptr;
        {
            const std::shared_lock lock(g_registry_mutex);
            const auto found = g_resources.find(b.Transition.pResource);
            if (found != g_resources.end() && found->second.role == dump::Role::LinearDepth) {
                depth = found->second.paired_depth;
            }
        }
        if (depth) {
            const dump::Calls calls{ORIGINAL(BarrierFn, slot::kListResourceBarrier),
                                    ORIGINAL(CopyTextureFn, slot::kListCopyTextureRegion)};
            view::copy_depth(self, calls, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        }
    }
}

void STDMETHODCALLTYPE barrier_hook(ID3D12GraphicsCommandList* self, UINT count,
                                    const D3D12_RESOURCE_BARRIER* barriers) {
    diag::hook_cost::Scope cost;
    if (recording() && barriers) {
        for (UINT i = 0; i < count; ++i) {
            if (barriers[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
                continue;
            }
            const auto& t = barriers[i].Transition;
            const std::string name = resource_name(t.pResource);
            if (name[0] == 'T' || name[0] == 'B') {
                add_line(self, text("    barrière %s : 0x%X -> 0x%X", name.c_str(),
                                    static_cast<unsigned>(t.StateBefore), static_cast<unsigned>(t.StateAfter)));
            }
        }
    }
    const auto* changed = shadow_once::active() ? shadow_once::on_barriers(count, barriers) : nullptr;
    cost.stop();
    if (!changed) {
        ORIGINAL(BarrierFn, slot::kListResourceBarrier)(self, count, barriers);
    } else if (!changed->empty()) {
        ORIGINAL(BarrierFn, slot::kListResourceBarrier)(self, static_cast<UINT>(changed->size()), changed->data());
    }
    fsr_control::on_barriers(self, count, barriers);
    if (recording() && barriers) {
        copy_finished_targets(self, count, barriers);
    }
    if (barriers && view::mode() != view::Mode::Off) {
        copy_for_view(self, count, barriers);
    }
}

void note_binding(UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, D3D12_CPU_DESCRIPTOR_HANDLE depth) {
    const void* color = count && targets ? view_resource(targets[0]) : nullptr;
    std::string role = "-";
    {
        const std::shared_lock lock(g_registry_mutex);
        const auto found = g_resources.find(color);
        if (found != g_resources.end()) {
            role = dump::role_name(found->second.role);
        }
    }
    const std::string line = text("%u cible(s), %s (rôle %s), profondeur %s", count,
                                  count && targets ? view_name(targets[0]).c_str() : "-", role.c_str(),
                                  view_name(depth).c_str());
    const std::lock_guard lock(g_search_mutex);
    if (g_search_found.size() < 24) {
        g_search_found.insert(line);
    }
}

void STDMETHODCALLTYPE set_targets_hook(ID3D12GraphicsCommandList* self, UINT count,
                                        const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL contiguous,
                                        const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    diag::hook_cost::Scope cost;
    bool prepass = false;
    bool scene = false;
    bool skin_light = false;
    if (depth && g_search.load(std::memory_order_relaxed)) {
        note_binding(count, targets, *depth);
    }
    if (shadow_cache::enabled() || pass_cost::running() || shadow_census::enabled() || shadow_trim::ready()) {
        auto* color =
            count == 1 && targets ? static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(targets[0]))) : nullptr;
        auto* depth_buffer = depth ? static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(*depth))) : nullptr;
        shadow_cache::on_targets(self, color, depth_buffer);
        shadow_census::on_targets(self, color, depth_buffer);
        shadow_trim::on_targets(self, color, depth_buffer);
        if (pass_cost::running()) {
            pass_cost::on_targets(self, color, depth_buffer);
        }
    }
    if (count == 1 && targets && depth) {
        const void* color = view_resource(targets[0]);
        const void* depth_resource = view_resource(*depth);
        classify_targets(color, depth_resource);
        prepass = is_prepass(color, depth_resource);
        if (prepass) {
            g_main_depth = depth_resource;
        } else {
            scene = is_scene(color, depth_resource);
            skin_light = !scene && jitter::enabled() && is_skin_light(color, depth_resource);
        }
    }
    {
        const void* color = count == 1 && targets ? view_resource(targets[0]) : nullptr;
        const std::shared_lock lock(g_registry_mutex);
        const auto found = g_resources.find(color);
        const bool velocity = found != g_resources.end() && found->second.role == dump::Role::Velocity;
        if (velocity) {
            t_velocity_list = self;
            fsr_control::on_velocity(self, color);
        } else if (t_velocity_list == self) {
            t_velocity_list = nullptr;
        }
    }
    if (hidden_census::busy()) {
        hidden_census::on_targets(self, prepass ? hidden_census::Pass::Prepass
                                        : scene ? hidden_census::Pass::Scene
                                                : hidden_census::Pass::None);
    }
    if (hidden_skip::active()) {
        hidden_skip::on_targets(self, prepass ? hidden_skip::Pass::Prepass
                                      : scene ? hidden_skip::Pass::Scene
                                              : hidden_skip::Pass::None,
                                depth ? view_resource(*depth) : nullptr);
    }
    if (prepass) {
        t_prepass_list = self;
    } else if (t_prepass_list == self) {
        t_prepass_list = nullptr;
    }
    if (recording()) {
        std::string line = "    cibles :";
        std::string names;
        for (UINT i = 0; targets && i < count; ++i) {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = targets[contiguous ? 0 : i];
            if (contiguous) {
                handle.ptr += static_cast<SIZE_T>(i) * g_rtv_increment;
            }
            line += text(" [%u] ", i) + view_name(handle);
            names += (i ? "," : "") + view_name(handle);
        }
        line += " | profondeur " + (depth ? view_name(*depth) : std::string("-"));
        const std::string depth_name = depth ? view_name(*depth) : std::string("-");
        with_list(self, [&](ListLog& list) {
            list.pass = line.substr(4);
            list.inventory.targets = names;
            list.inventory.depth = depth_name;
        });
        add_line(self, std::move(line));
    }
    // Avant de passer à la suite : FSR s'exécute quand le jeu quitte la scène pour le bloom.
    if (count == 1 && targets) {
        D3D12_RESOURCE_DESC target{};
        const void* target_resource = nullptr;
        bool backbuffer = false;
        {
            const void* color = view_resource(targets[0]);
            const std::shared_lock lock(g_registry_mutex);
            const auto found = g_resources.find(color);
            if (found != g_resources.end()) {
                target = found->second.desc;
                target_resource = color;
                backbuffer = found->second.name.rfind("BACKBUFFER", 0) == 0;
            }
        }
        // Temps par passe : le travail du plugin à ce moment (FSR au bloom) forme son propre segment.
        const bool timed = g_passtime_on.load() && inventory::active() && g_frame_number.load() == 1 &&
                           !list_state::ours_active();
        if (timed) {
            passtime::mark(self, "plugin : FSR (préparation, agrandissement, recopie)");
            with_list(self, [](ListLog& list) { list.last_mark = "plugin"; });
        }
        fsr_control::on_targets(self, target, depth != nullptr, target_resource, backbuffer);
        // P3 : pendant un relevé, le masque généré et la scène copiée partent aussi vers le disque.
        // Ce crochet tourne aussi sur les threads de FidelityFX : jamais de verrou de l'upscaler hors relevé.
        ID3D12Resource* mask = nullptr;
        ID3D12Resource* opaque = nullptr;
        if (recording() && fsr::take_reactive_textures(mask, opaque)) {
            const dump::Calls calls{ORIGINAL(BarrierFn, slot::kListResourceBarrier),
                                    ORIGINAL(CopyTextureFn, slot::kListCopyTextureRegion)};
            const int frame = g_frame_number.load();
            dump::copy_texture(self, calls, dump::Role::ReactiveMask, mask, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               frame);
            dump::copy_texture(self, calls, dump::Role::OpaqueScene, opaque, D3D12_RESOURCE_STATE_COPY_DEST, frame);
        }
        // Image agrandie par FSR : copiée sur la command list de FSR, à la cible suivante (le bloom).
        ID3D12Resource* upscaled = nullptr;
        D3D12_RESOURCE_STATES upscaled_state = D3D12_RESOURCE_STATE_COMMON;
        if (recording() && fsr::take_upscaled(self, upscaled, upscaled_state)) {
            const dump::Calls calls{ORIGINAL(BarrierFn, slot::kListResourceBarrier),
                                    ORIGINAL(CopyTextureFn, slot::kListCopyTextureRegion)};
            dump::copy_texture(self, calls, dump::Role::Upscaled, upscaled, upscaled_state, g_frame_number.load());
        }
    }
    // Ombres écrites une seule fois : la copie n'est pas branchée. Les autres suivis ont vu la demande du jeu.
    const bool alone =
        shadow_once::active() && !list_state::ours_active() &&
        shadow_once::on_targets(
            self, count == 1 && targets ? static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(targets[0]))) : nullptr,
            depth ? static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(*depth))) : nullptr,
            count == 1 ? targets : nullptr, depth);
    cost.stop();
    ORIGINAL(SetTargetsFn, slot::kListOMSetRenderTargets)(self, alone ? 0 : count, alone ? nullptr : targets, contiguous,
                                                          depth);
    if (region::enabled()) {
        // Taille de la première cible, ou de la profondeur seule.
        UINT width = 0, height = 0, depth_width = 0, depth_height = 0;
        // Les vues avant le verrou : view_resource le prend aussi, et un shared_mutex repris par le même thread se
        // bloque dès qu'un autre thread attend pour écrire (jeu figé : FidelityFX créait une vue à ce moment).
        const void* first_target = count && targets ? view_resource(targets[0]) : nullptr;
        const void* depth_target = depth ? view_resource(*depth) : nullptr;
        {
            const std::shared_lock lock(g_registry_mutex);
            const auto size = [&](const void* resource, UINT& w, UINT& h) {
                const auto found = g_resources.find(resource);
                if (found != g_resources.end()) {
                    w = static_cast<UINT>(found->second.desc.Width);
                    h = found->second.desc.Height;
                }
            };
            if (first_target) {
                size(first_target, width, height);
            }
            if (depth_target) {
                size(depth_target, depth_width, depth_height);
            }
        }
        if (prepass) {
            region::begin(self, depth_width, depth_height);
        }
        if (width == 0) {
            width = depth_width;
            height = depth_height;
        }
        if (region::on_targets(self, width, height)) {
            D3D12_VIEWPORT views[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
            D3D12_VIEWPORT shifted[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
            D3D12_RECT rects[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
            if (const UINT n = region::current_viewports(self, views)) {
                jitter::on_viewports(self, n, views, shifted);
                ORIGINAL(ViewportsFn, slot::kListRSSetViewports)(self, n, shifted);
            }
            if (const UINT n = region::current_scissors(self, rects)) {
                ORIGINAL(ScissorFn, slot::kListRSSetScissorRects)(self, n, rects);
            }
        }
    }
    if (prepass) {
        fsr_control::on_prepass(self, view_resource(*depth));
    } else if (scene) {
        fsr_control::on_scene(self, view_resource(targets[0]));
    } else {
        fsr_control::on_other_target(self);
    }

    D3D12_VIEWPORT adjusted[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    const UINT viewports = jitter::on_targets(self, prepass || scene || skin_light, adjusted);
    if (viewports) {
        ORIGINAL(ViewportsFn, slot::kListRSSetViewports)(self, viewports, adjusted);
        if (recording()) {
            add_line(self, text("      redéfini %.4f,%.4f %.0fx%.0f", adjusted[0].TopLeftX, adjusted[0].TopLeftY,
                                adjusted[0].Width, adjusted[0].Height));
        }
    }
    if (prepass && recording()) {
        const jitter::Offset offset = jitter::current(self);
        add_line(self, text("    jitter image %d : %.6f %.6f", g_frame_number.load(), offset.x, offset.y));
    }
}

void STDMETHODCALLTYPE clear_depth_hook(ID3D12GraphicsCommandList* self, D3D12_CPU_DESCRIPTOR_HANDLE view,
                                        D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8 stencil, UINT count,
                                        const D3D12_RECT* rects) {
    diag::hook_cost::Scope cost;
    if (recording()) {
        add_line(self, text("    efface profondeur %s à %.3f", view_name(view).c_str(), depth));
    }
    if (hidden_skip::active()) {
        hidden_skip::on_depth_clear(view_resource(view));
    }
    D3D12_RECT kept[3];
    if (const unsigned spared = shadow_cache::clear_rects(
            static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(view))), count, kept)) {
        count = spared;
        rects = kept;
    }
    cost.stop();
    ORIGINAL(ClearDepthFn, slot::kListClearDepthStencilView)(self, view, flags, depth, stencil, count, rects);
}

void STDMETHODCALLTYPE clear_target_hook(ID3D12GraphicsCommandList* self, D3D12_CPU_DESCRIPTOR_HANDLE view,
                                         const FLOAT* color, UINT count, const D3D12_RECT* rects) {
    diag::hook_cost::Scope cost;
    if (color) {
        classify_clear(view_resource(view), color);
    }
    if (recording() && color) {
        add_line(self, text("    efface %s à (%.2f %.2f %.2f %.2f)", view_name(view).c_str(), color[0], color[1],
                            color[2], color[3]));
    }
    D3D12_RECT kept[3];
    if (const unsigned spared = shadow_cache::clear_rects(
            static_cast<ID3D12Resource*>(const_cast<void*>(view_resource(view))), count, kept)) {
        count = spared;
        rects = kept;
    }
    cost.stop();
    if (shadow_once::skip_clear(view_resource(view))) {
        return;
    }
    ORIGINAL(ClearTargetFn, slot::kListClearRenderTargetView)(self, view, color, count, rects);
}

void STDMETHODCALLTYPE begin_event_hook(ID3D12GraphicsCommandList* self, UINT metadata, const void* data, UINT size) {
    diag::hook_cost::Scope cost;
    // Marqueurs PIX : 0 = UTF-16, 1 = ANSI. Les autres encodages sont ignorés.
    if (recording() && data && size && metadata <= 1) {
        if (metadata == 1) {
            add_line(self, "    marqueur " + std::string(static_cast<const char*>(data), strnlen_s(
                                                             static_cast<const char*>(data), size)));
        } else {
            char utf8[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, static_cast<const wchar_t*>(data), static_cast<int>(size / 2), utf8,
                                sizeof(utf8) - 1, nullptr, nullptr);
            add_line(self, std::string("    marqueur ") + utf8);
        }
    }
    cost.stop();
    ORIGINAL(BeginEventFn, slot::kListBeginEvent)(self, metadata, data, size);
}

void record_constants(ID3D12GraphicsCommandList* self, const char* kind, UINT root,
                      D3D12_GPU_VIRTUAL_ADDRESS address) {
    std::string pass;
    with_list(self, [&](ListLog& list) { pass = list.pass; });
    constants::record(g_frame_number.load(), pass, kind, root, address);
}

void STDMETHODCALLTYPE graphics_cbv_hook(ID3D12GraphicsCommandList* self, UINT root,
                                         D3D12_GPU_VIRTUAL_ADDRESS address) {
    diag::hook_cost::Scope cost;
    if (recording()) {
        record_constants(self, "graphics", root, address);
    }
    shadow_census::on_cbv(root, address);
    address = shadow_cache::on_cbv(self, root, address);
    list_state::on_cbv(self, list_state::kGraphics, root, address);
    cost.stop();
    ORIGINAL(RootCbvFn, slot::kListSetGraphicsRootCbv)(self, root, address);
}

void STDMETHODCALLTYPE compute_cbv_hook(ID3D12GraphicsCommandList* self, UINT root,
                                        D3D12_GPU_VIRTUAL_ADDRESS address) {
    diag::hook_cost::Scope cost;
    // La caméra de la scène : paramètre 0 du calcul pendant la pré-passe de profondeur.
    if (root == 0 && t_prepass_list == self) {
        unsigned char bytes[sizeof(camera::Block)];
        camera::Block block;
        ++g_camera_reads;
        if (!constants::read(address, bytes, sizeof(bytes))) {
            ++g_camera_unreadable;
        } else if (!camera::parse(bytes, sizeof(bytes), block)) {
            ++g_camera_rejected;
        } else {
            camera::submit(block);
            shadow_census::on_camera(block);
        }
    }
    if (recording()) {
        record_constants(self, "compute", root, address);
    }
    list_state::on_cbv(self, list_state::kCompute, root, address);
    cost.stop();
    ORIGINAL(RootCbvFn, slot::kListSetComputeRootCbv)(self, root, address);
}

// Relevé et tri des ombres seulement : sommets, indices et sorte de triangles branchés.
using TopologyFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, D3D12_PRIMITIVE_TOPOLOGY);

using PredicationFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12Resource*, UINT64, D3D12_PREDICATION_OP);

void STDMETHODCALLTYPE predication_hook(ID3D12GraphicsCommandList* self, ID3D12Resource* buffer, UINT64 offset,
                                        D3D12_PREDICATION_OP operation) {
    hidden_skip::on_predication(self, buffer);
    ORIGINAL(PredicationFn, slot::kListSetPredication)(self, buffer, offset, operation);
}

void STDMETHODCALLTYPE topology_hook(ID3D12GraphicsCommandList* self, D3D12_PRIMITIVE_TOPOLOGY topology) {
    diag::hook_cost::Scope cost;
    shadow_trim::on_topology(self, topology);
    cost.stop();
    ORIGINAL(TopologyFn, slot::kListIASetPrimitiveTopology)(self, topology);
}

void STDMETHODCALLTYPE vertex_buffers_hook(ID3D12GraphicsCommandList* self, UINT first, UINT count,
                                           const D3D12_VERTEX_BUFFER_VIEW* views) {
    diag::hook_cost::Scope cost;
    shadow_census::on_vertex_buffers(self, first, count, views);
    shadow_trim::on_vertex_buffers(self, first, count, views);
    cost.stop();
    ORIGINAL(VertexBuffersFn, slot::kListIASetVertexBuffers)(self, first, count, views);
}

void STDMETHODCALLTYPE index_buffer_hook(ID3D12GraphicsCommandList* self, const D3D12_INDEX_BUFFER_VIEW* view) {
    diag::hook_cost::Scope cost;
    shadow_census::on_index_buffer(self, view);
    if (hidden_census::busy()) {
        hidden_census::on_index_buffer(self, view);
    }
    shadow_trim::on_index_buffer(self, view);
    if (hidden_skip::active()) {
        hidden_skip::on_index_buffer(self, view);
    }
    cost.stop();
    ORIGINAL(IndexBufferFn, slot::kListIASetIndexBuffer)(self, view);
}

void patch_list(void* list) {
    const auto patch = [list](unsigned index, auto* detour) {
        hooks::patch_vtable(list, index, reinterpret_cast<void*>(detour), hooks::kListGroup);
    };
    patch(slot::kListReset, &reset_hook);
    patch(slot::kListDrawInstanced, &draw_hook);
    patch(slot::kListDrawIndexedInstanced, &draw_indexed_hook);
    patch(slot::kListDispatch, &dispatch_hook);
    patch(slot::kListExecuteIndirect, &indirect_hook);
    patch(slot::kListCopyTextureRegion, &copy_texture_hook);
    if (inventory::active() || shadow_trim::ready()) {
        patch(slot::kListCopyBufferRegion, &copy_buffer_hook);
    }
    patch(slot::kListCopyResource, &copy_resource_hook);
    patch(slot::kListResolveSubresource, &resolve_hook);
    patch(slot::kListRSSetViewports, &viewports_hook);
    patch(slot::kListRSSetScissorRects, &scissor_hook);
    patch(slot::kListResourceBarrier, &barrier_hook);
    patch(slot::kListSetGraphicsRootCbv, &graphics_cbv_hook);
    patch(slot::kListSetComputeRootCbv, &compute_cbv_hook);
    patch(slot::kListOMSetRenderTargets, &set_targets_hook);
    patch(slot::kListClearDepthStencilView, &clear_depth_hook);
    patch(slot::kListClearRenderTargetView, &clear_target_hook);
    patch(slot::kListBeginEvent, &begin_event_hook);
    patch(slot::kListSetPredication, &predication_hook);
    if (shadow_census::enabled() || shadow_trim::ready()) {
        patch(slot::kListIASetVertexBuffers, &vertex_buffers_hook);
        patch(slot::kListIASetIndexBuffer, &index_buffer_hook);
        patch(slot::kListIASetPrimitiveTopology, &topology_hook);
    }
    list_state::patch_list(list);
}

// ---------------------------------------------------------------- device et queue

using CreateListFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, D3D12_COMMAND_LIST_TYPE,
                                                 ID3D12CommandAllocator*, ID3D12PipelineState*, REFIID, void**);
using CreateList1Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device4*, UINT, D3D12_COMMAND_LIST_TYPE,
                                                  D3D12_COMMAND_LIST_FLAGS, REFIID, void**);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*,
                                             D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateDsvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*,
                                             D3D12_CPU_DESCRIPTOR_HANDLE);
using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

// Patche la vtable si l'objet est bien une command list graphique.
void patch_if_graphics_list(void* object) {
    ID3D12GraphicsCommandList* list = nullptr;
    if (SUCCEEDED(static_cast<IUnknown*>(object)->QueryInterface(__uuidof(ID3D12GraphicsCommandList),
                                                                 reinterpret_cast<void**>(&list)))) {
        patch_list(list);
        list->Release();
    }
}

HRESULT STDMETHODCALLTYPE create_list_hook(ID3D12Device* self, UINT node, D3D12_COMMAND_LIST_TYPE type,
                                           ID3D12CommandAllocator* allocator, ID3D12PipelineState* state, REFIID riid,
                                           void** list) {
    const HRESULT result =
        ORIGINAL(CreateListFn, slot::kDeviceCreateCommandList)(self, node, type, allocator, state, riid, list);
    if (SUCCEEDED(result) && list && *list) {
        patch_if_graphics_list(*list);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE create_list1_hook(ID3D12Device4* self, UINT node, D3D12_COMMAND_LIST_TYPE type,
                                            D3D12_COMMAND_LIST_FLAGS flags, REFIID riid, void** list) {
    const HRESULT result =
        ORIGINAL(CreateList1Fn, slot::kDeviceCreateCommandList1)(self, node, type, flags, riid, list);
    if (SUCCEEDED(result) && list && *list) {
        patch_if_graphics_list(*list);
    }
    return result;
}

void remember_view(D3D12_CPU_DESCRIPTOR_HANDLE handle, const void* resource) {
    const std::unique_lock lock(g_registry_mutex);
    g_views[handle.ptr] = resource;
}

using CreatePipelineFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID,
                                                     void**);

// Zone de rendu réduite selon le mode choisi dans le menu ou le launcher (nier_fsr.json).
void read_region_flag();  // plus bas, avec les versions des pipelines

// P2 : pixel shaders de classe U (voir notes/passes.md). Les lectures de l'écran au TEXCOORD0 sont ramenées à la
// zone de rendu ; `keep` : numéros des instructions qui gardent le TEXCOORD0 d'origine (calcul de position).
struct RegionShader {
    uint64_t fingerprint;
    std::set<unsigned> keep;
    const char* name;
    bool fit_screen = false;  // rebâtit une position 3D : conversion en -1..1 et bords à adapter
};
const RegionShader kRegionShaders[] = {
    {0x3174281474b6d949ull, {}, "réduction de la profondeur"},
    {0xc8f210802763947bull, {}, "mips de la profondeur"},
    {0x8e6131941a2d2cbeull, {}, "flou de l'occlusion"},
    {0x229651a1d5000ac1ull, {}, "agrandissement de l'occlusion"},
    {0x006932cb10c74535ull, {}, "mélange du flou de peau"},
    {0x0eaa8d9503f890e3ull, {}, "diffusion, flou horizontal"},
    {0xfbea3d8b9615daa5ull, {}, "diffusion, flou vertical"},
    {0x949b272ad7930215ull, {}, "diffusion, composition"},
    {0x5dd069a9c80cedd2ull, {}, "copie de la scène"},
    {0xc33cefcf549abb2eull, {3}, "flou de peau, horizontal"},
    {0xbb0283bd7ce758e2ull, {3}, "flou de peau, vertical"},
    {0xa6a0b6a1647b4269ull, {}, "occlusion ambiante", true},
    {0xe82de664a3f059a0ull, {}, "brouillard volumétrique", true},
    {0x4b724da853e48ecfull, {}, "flou de mouvement"},
    // Ville inondée : l'image sous le brouillard (t10) est lue en pleine taille ; la texture 512 (t0) et les
    // instructions qui lisent v1.z gardent les coordonnées d'origine.
    {0xe3b458cb91dbbcb6ull, {0, 2, 10}, "composition du brouillard"},
};

// ---- Versions des pipelines du jeu (P2 zone réduite, P4 vitesse des objets), refaites en cours de partie ----
// Les versions dépendent du mode (le ratio est écrit dans les shaders retouchés) et de la vitesse des objets. Pour
// changer l'un ou l'autre sans redémarrer, le plugin garde une copie de la description de chaque pipeline concerné
// (quelques dizaines) ; au changement, un thread à part crée les versions pour les nouveaux réglages, puis on bascule
// au Present suivant. Les versions déjà faites sont gardées : revenir à un réglage déjà vu est immédiat.

struct VariantKey {
    int ratio_milli = 1000;  // 1000 : pas de zone réduite
    bool velocity = false;
    bool operator<(const VariantKey& o) const {
        return ratio_milli != o.ratio_milli ? ratio_milli < o.ratio_milli : velocity < o.velocity;
    }
    bool operator==(const VariantKey& o) const { return ratio_milli == o.ratio_milli && velocity == o.velocity; }
    float ratio() const { return static_cast<float>(ratio_milli) / 1000.0f; }
};

struct Made {
    ID3D12PipelineState* region = nullptr;
    ID3D12PipelineState* window = nullptr;
    ID3D12PipelineState* always = nullptr;
};

// P4 : les shaders du jeu qui font la vitesse et le flou de mouvement (voir notes/passes.md).
struct VelocityShader {
    uint64_t fingerprint;
    bool vertex;
    bool (*patch)(const void*, size_t, std::vector<uint8_t>&);
    const char* name;
    bool reads_screen = false;  // lit l'écran par ses coordonnées d'entrée : à adapter aussi à la zone réduite
};
const uint64_t kObjectVelocityPixel = 0xf69e587412ba4850ull;
const VelocityShader kVelocityShaders[] = {
    {0xa4f4147be50789eeull, true, &shader_patch::signed_object_velocity, "vitesse des objets (signe, sans seuil ni étirement)"},
    {0x4f81d3c6a6ea2faeull, false, &shader_patch::neutral_camera_velocity, "vitesse de la caméra (neutre)", true},
    {0x4b724da853e48ecfull, false, &shader_patch::disable_motion_blur, "flou de mouvement (coupé)", true},
};

uint64_t print_of(const D3D12_SHADER_BYTECODE& code) {
    return code.pShaderBytecode ? shader_patch::fingerprint(code.pShaderBytecode, code.BytecodeLength) : 0;
}

// Le pipeline peut recevoir une version selon le mode ou la vitesse des objets.
bool variant_source(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    const uint64_t vertex = print_of(desc.VS);
    const uint64_t pixel = print_of(desc.PS);
    if (vertex == 0xc23e3f4c4e25a4daull || vertex == 0x7e916fd68d5fe90bull || pixel == 0x9de3139f2f3c4f15ull ||
        pixel == 0xa90eb2374a204276ull) {
        return true;
    }
    for (const RegionShader& shader : kRegionShaders) {
        if (shader.fingerprint == pixel) return true;
    }
    for (const VelocityShader& shader : kVelocityShaders) {
        if (shader.fingerprint == (shader.vertex ? vertex : pixel)) return true;
    }
    return false;
}

// Crée les versions d'un pipeline pour `key`. `self` : le device (nom exigé par ORIGINAL).
Made make_variants(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, VariantKey key) {
    Made out;
    const bool reduced = key.ratio_milli > 1000;
    const float inverse = 1.0f / key.ratio();
    const auto create = [&](const D3D12_GRAPHICS_PIPELINE_STATE_DESC& replaced, ID3D12PipelineState*& made) {
        return ORIGINAL(CreatePipelineFn, slot::kDeviceCreateGraphicsPipelineState)(self, &replaced,
                                                                                    IID_PPV_ARGS(&made));
    };
    const uint64_t vertex_print = reduced ? print_of(desc->VS) : 0;
    if (vertex_print == 0xc23e3f4c4e25a4daull || vertex_print == 0x7e916fd68d5fe90bull) {
        // Masque d'ombres : le vertex shader porte les deux jeux de coordonnées. Deux formes selon le lieu.
        const bool dxil = vertex_print == 0xc23e3f4c4e25a4daull;
        const char* form = dxil ? "DXIL" : "SM 5";
        std::vector<uint8_t> vertex;
        if (shader_patch::compile_shadow_mask_vertex(key.ratio(), dxil, vertex)) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC replaced = *desc;
            replaced.VS = {vertex.data(), vertex.size()};
            const HRESULT made = create(replaced, out.region);
            if (SUCCEEDED(made)) {
                diag::log("P2 : masque d'ombres (%s) : version pour la zone réduite prête", form);
            } else {
                out.region = nullptr;
                diag::log("P2 : masque d'ombres (%s) : version pour la zone réduite refusée (0x%08x)", form,
                          static_cast<unsigned>(made));
            }
        } else {
            diag::log("P2 : masque d'ombres : pas de vertex shader précompilé pour ce ratio");
        }
    }
    if (reduced && desc->PS.pShaderBytecode) {
        const uint64_t print = print_of(desc->PS);
        // Brume éclairée (particules de la Cité engloutie) : lit le brouillard avec une position d'écran calculée par
        // son vertex shader (TEXCOORD2 x g_TargetUvParam), donc hors de la zone réduite : grand rectangle net.
        if (print == 0x9de3139f2f3c4f15ull) {
            std::vector<uint8_t> patched;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC replaced = *desc;
            if (shader_patch::scale_mul_result(desc->PS.pShaderBytecode, desc->PS.BytecodeLength, 20, inverse, patched) &&
                (replaced.PS = {patched.data(), patched.size()}, true) && SUCCEEDED(create(replaced, out.region))) {
                diag::log("P2 : brume éclairée : version pour la zone réduite prête");
            } else {
                out.region = nullptr;
                diag::log("P2 : brume éclairée : retouche impossible");
            }
        }
        if (print == 0xa90eb2374a204276ull) {  // brouillard local, dessiné dans une texture 512x512
            std::vector<uint8_t> patched;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC replaced = *desc;
            if (shader_patch::scale_size_query(desc->PS.pShaderBytecode, desc->PS.BytecodeLength, inverse, patched) &&
                (replaced.PS = {patched.data(), patched.size()}, true) && SUCCEEDED(create(replaced, out.window))) {
                diag::log("P2 : brouillard local : version pour la zone réduite prête");
            } else {
                out.window = nullptr;
                diag::log("P2 : brouillard local : retouche impossible");
            }
        }
        for (const RegionShader& shader : kRegionShaders) {
            if (shader.fingerprint != print) {
                continue;
            }
            std::vector<uint8_t> patched;
            unsigned changed = 0;
            if (shader_patch::scale_input_uv(desc->PS.pShaderBytecode, desc->PS.BytecodeLength, inverse, shader.keep,
                                             patched, &changed, shader.fit_screen)) {
                D3D12_GRAPHICS_PIPELINE_STATE_DESC replaced = *desc;
                replaced.PS = {patched.data(), patched.size()};
                const HRESULT made = create(replaced, out.region);
                if (SUCCEEDED(made)) {
                    diag::log("P2 : %s (%016llx) : version pour la zone réduite prête (%u lectures)", shader.name,
                              static_cast<unsigned long long>(print), changed);
                } else {
                    out.region = nullptr;
                    diag::log("P2 : %s : version pour la zone réduite refusée (0x%08x)", shader.name,
                              static_cast<unsigned>(made));
                }
            } else {
                diag::log("P2 : %s : retouche impossible", shader.name);
            }
        }
    }
    if (key.velocity) {
        for (const VelocityShader& shader : kVelocityShaders) {
            const D3D12_SHADER_BYTECODE& code = shader.vertex ? desc->VS : desc->PS;
            if (print_of(code) != shader.fingerprint) {
                continue;
            }
            std::vector<uint8_t> patched;
            if (!shader.patch(code.pShaderBytecode, code.BytecodeLength, patched)) {
                diag::log("P4 : %s : retouche impossible", shader.name);
                continue;
            }
            D3D12_GRAPHICS_PIPELINE_STATE_DESC replaced = *desc;
            // Objets : les pixels sont aussi marqués, seulement avec la vitesse corrigée (sinon un déplacement négatif,
            // mis à zéro par le jeu, passerait pour un objet immobile).
            std::vector<uint8_t> marked;
            if (shader.vertex && print_of(desc->PS) == kObjectVelocityPixel &&
                shader_patch::marked_object_velocity(desc->PS.pShaderBytecode, desc->PS.BytecodeLength, marked)) {
                replaced.PS = {marked.data(), marked.size()};
            }
            (shader.vertex ? replaced.VS : replaced.PS) = {patched.data(), patched.size()};
            const HRESULT made = create(replaced, out.always);
            if (!SUCCEEDED(made)) {
                out.always = nullptr;
                diag::log("P4 : %s : version refusée (0x%08x)", shader.name, static_cast<unsigned>(made));
                continue;
            }
            diag::log("P4 : %s : version prête%s", shader.name, marked.empty() ? "" : ", pixels marqués");
            // Zone réduite (P2) : le flou lit l'écran par ses coordonnées d'entrée, comme les autres passes.
            std::vector<uint8_t> scaled;
            if (shader.reads_screen && reduced &&
                shader_patch::scale_input_uv(patched.data(), patched.size(), inverse, {}, scaled)) {
                D3D12_GRAPHICS_PIPELINE_STATE_DESC in_region = *desc;
                in_region.PS = {scaled.data(), scaled.size()};
                if (SUCCEEDED(create(in_region, out.region))) {
                    diag::log("P4 : %s : version pour la zone réduite prête", shader.name);
                } else {
                    out.region = nullptr;
                }
            }
        }
    }
    return out;
}

using VariantMap = std::unordered_map<ID3D12PipelineState*, Made>;

std::mutex g_variants_mutex;
ID3D12Device* g_variants_device = nullptr;
std::vector<std::pair<ID3D12PipelineState*, std::shared_ptr<PipelineCopy>>> g_sources;
std::map<VariantKey, VariantMap> g_built;  // jamais libérées : un pipeline peut encore servir sur la carte
VariantKey g_live;                         // réglages des versions liées en ce moment
std::atomic<bool> g_building{false};

void install_variants(const VariantMap& map) {
    std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> region, window, always;
    for (const auto& [game, made] : map) {
        if (made.region) region[game] = made.region;
        if (made.window) window[game] = made.window;
        if (made.always) always[game] = made.always;
    }
    list_state::replace_variants(std::move(region), std::move(window), std::move(always));
}

// Nouveau pipeline du jeu concerné : copie gardée, versions pour les réglages en cours tout de suite.
void on_variant_source(ID3D12Device* self, ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    pipeline->AddRef();  // l'adresse ne doit pas être réutilisée par un autre pipeline
    auto copy = std::make_shared<PipelineCopy>(desc);
    std::unique_lock lock(g_variants_mutex);
    g_variants_device = self;
    g_sources.emplace_back(pipeline, copy);
    const VariantKey key = g_live;
    lock.unlock();
    const Made made = make_variants(self, &copy->desc, key);
    lock.lock();
    g_built[key][pipeline] = made;
    if (g_live == key) {
        install_variants(g_built[key]);
    }
}

// Réglages voulus d'après le menu (mode, FSR, vitesse des objets).
VariantKey wanted_key() {
    VariantKey key;
    const int mode = menu::mode();
    if (mode >= 1 && menu::fsr_enabled() && !region::blocked()) {
        key.ratio_milli = static_cast<int>(std::lround(region::ratio_for_mode(mode - 1) * 1000.0f));
    }
    key.velocity = menu::object_velocity_needed();
    return key;
}

void apply_key(VariantKey key) {
    const float ratio = key.ratio();
    region::configure(ratio);
    const float bias = menu::mode() >= 1 && menu::fsr_enabled() && !region::blocked()
                           ? mip_bias::for_ratio(ratio) : 0.0f;
    mip_bias::set_live(bias);
    blur_force::set_wanted(key.velocity);
    fsr_control::request_reset();
}

// Au Present : si le mode, FSR ou la vitesse des objets ont changé, versions faites ailleurs puis bascule.
void update_variants() {
    static unsigned frames = 0;
    if (frames++ % 30 != 0) return;
    const VariantKey key = wanted_key();
    // Off et Native AA ont la même zone (1,0) mais pas le même décalage de mipmap : suivi à part.
    const bool upscaling = menu::mode() >= 1 && menu::fsr_enabled() && !region::blocked();
    std::unique_lock lock(g_variants_mutex);
    if (key == g_live) {
        lock.unlock();
        mip_bias::set_live(upscaling ? mip_bias::for_ratio(key.ratio()) : 0.0f);
        return;
    }
    const VariantMap& have = g_built[key];
    std::vector<std::pair<ID3D12PipelineState*, std::shared_ptr<PipelineCopy>>> missing;
    for (const auto& source : g_sources) {
        if (!have.contains(source.first)) missing.push_back(source);
    }
    if (missing.empty()) {
        const VariantKey before = g_live;
        g_live = key;
        install_variants(g_built[key]);
        lock.unlock();
        apply_key(key);
        diag::log("réglages appliqués sans redémarrage : zone de rendu %.2f -> %.2f, vitesse des objets %s -> %s",
                  before.ratio(), key.ratio(), before.velocity ? "oui" : "non", key.velocity ? "oui" : "non");
        return;
    }
    if (g_building.exchange(true)) return;
    ID3D12Device* device = g_variants_device;
    lock.unlock();
    diag::log("réglages changés : %zu version(s) de pipeline à préparer (zone %.2f, vitesse des objets %s)",
              missing.size(), key.ratio(), key.velocity ? "oui" : "non");
    std::thread([device, key, missing] {
        VariantMap made;
        for (const auto& [pipeline, copy] : missing) {
            made[pipeline] = make_variants(device, &copy->desc, key);
        }
        {
            const std::lock_guard guard(g_variants_mutex);
            for (const auto& entry : made) g_built[key][entry.first] = entry.second;
        }
        g_building = false;
    }).detach();
}

void read_region_flag() {
    menu::refresh();
    const VariantKey key = wanted_key();
    {
        const std::lock_guard lock(g_variants_mutex);
        g_live = key;
    }
    region::configure(key.ratio());
    const float bias = menu::mode() >= 1 && menu::fsr_enabled() ? mip_bias::for_ratio(key.ratio()) : 0.0f;
    mip_bias::set(bias);
    diag::log("FSR mode %d : zone de rendu %.2f, décalage de mipmap %.2f, vitesse des objets %s", menu::mode(),
              key.ratio(), bias, key.velocity ? "oui" : "non");
}

HRESULT STDMETHODCALLTYPE create_pipeline_hook(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,
                                               REFIID riid, void** pipeline) {
    LARGE_INTEGER before, after;
    QueryPerformanceCounter(&before);
    const HRESULT result = ORIGINAL(CreatePipelineFn, slot::kDeviceCreateGraphicsPipelineState)(self, desc, riid,
                                                                                               pipeline);
    QueryPerformanceCounter(&after);
    pipeline_clock::created.fetch_add(1, std::memory_order_relaxed);
    pipeline_clock::ticks.fetch_add(static_cast<uint64_t>(after.QuadPart - before.QuadPart), std::memory_order_relaxed);
    if (SUCCEEDED(result) && desc && pipeline && *pipeline && variant_source(*desc)) {
        on_variant_source(self, static_cast<ID3D12PipelineState*>(*pipeline), *desc);
    }
    // Toujours reconnu (peu coûteux) : le masque peut être activé ou coupé sans recréer les pipelines.
    if (SUCCEEDED(result) && desc && pipeline && *pipeline && desc->PS.pShaderBytecode) {
        transparents::on_pipeline(static_cast<ID3D12PipelineState*>(*pipeline), *desc,
                                  shader_patch::fingerprint(desc->PS.pShaderBytecode, desc->PS.BytecodeLength));
    }
    if (SUCCEEDED(result) && desc && pipeline && *pipeline) {
        pass_cost::on_pipeline(*pipeline, print_of(desc->PS.pShaderBytecode ? desc->PS : desc->VS));
        hidden_census::on_pipeline(*pipeline, *desc, print_of(desc->VS), print_of(desc->PS));
        hidden_skip::on_pipeline(*pipeline, *desc, desc->PS.pShaderBytecode ? print_of(desc->PS) : 0);
        shadow_once::on_pipeline(self, static_cast<ID3D12PipelineState*>(*pipeline), *desc, print_of(desc->PS));
        if (shadow_census::enabled()) {
            shadow_census::on_pipeline(*pipeline, *desc, print_of(desc->VS));
        }
        if (shadow_trim::ready()) {
            shadow_trim::on_pipeline(*pipeline, *desc, print_of(desc->VS),
                                     desc->PS.pShaderBytecode ? print_of(desc->PS) : 0);
        }
        if (pass_swap::enabled() && desc->PS.pShaderBytecode) {
            pass_swap::on_pipeline(static_cast<ID3D12PipelineState*>(*pipeline), *desc, print_of(desc->PS));
        }
        shaders::on_pipeline_created(static_cast<ID3D12PipelineState*>(*pipeline), *desc);
        inventory::on_graphics_pipeline(static_cast<ID3D12PipelineState*>(*pipeline), *desc);
    }
    return result;
}

void STDMETHODCALLTYPE create_rtv_hook(ID3D12Device* self, ID3D12Resource* resource,
                                       const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    remember_view(handle, resource);
    ORIGINAL(CreateRtvFn, slot::kDeviceCreateRenderTargetView)(self, resource, desc, handle);
}

void STDMETHODCALLTYPE create_dsv_hook(ID3D12Device* self, ID3D12Resource* resource,
                                       const D3D12_DEPTH_STENCIL_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    remember_view(handle, resource);
    ORIGINAL(CreateDsvFn, slot::kDeviceCreateDepthStencilView)(self, resource, desc, handle);
}

void STDMETHODCALLTYPE execute_hook(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
#if NIER_FSR_BENCH
    bench::metrics::on_execute(self);  // horodatage GPU de début d'image (benchmark)
#endif
    if (g_state.load() == State::Writing) {
        const std::lock_guard lock(g_lists_mutex);
        for (UINT i = 0; lists && i < count; ++i) {
            const auto found = g_lists.find(lists[i]);
            g_report += text("  command list %p (queue %p)\n", static_cast<void*>(lists[i]),
                             static_cast<void*>(self));
            if (found == g_lists.end()) {
                continue;
            }
            flush_pass(found->second);
            for (const std::string& line : found->second.lines) {
                g_report += line + "\n";
            }
        }
    }
#if NIER_FSR_BENCH
    if (bench::gpu_gaps::running()) {
        bench::gpu_gaps::on_execute(self, count, lists, [&](UINT all, ID3D12CommandList* const* with) {
            ORIGINAL(ExecuteFn, slot::kQueueExecuteCommandLists)(self, all, with);
        });
        return;
    }
#endif
    ORIGINAL(ExecuteFn, slot::kQueueExecuteCommandLists)(self, count, lists);
}

// ---------------------------------------------------------------- déclenchement

// Touche Origine (jeu au premier plan) : rien -> profondeur -> mouvements.
void check_view_key() {
    static bool was_down = false;
    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    const bool down = foreground == GetCurrentProcessId() && (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;
    if (down && !was_down) {
        view::cycle();
    }
    was_down = down;
}

// Écrit le relevé de la période écoulée s'il a changé, et décide s'il faut en faire un autre.
void report_search(bool search) {
    static std::set<std::string> written;
    const std::lock_guard lock(g_search_mutex);
    if (!g_search_found.empty() && g_search_found != written) {
        for (const std::string& line : g_search_found) {
            diag::log("sans pré-passe : %s", line.c_str());
        }
        written = g_search_found;
    }
    g_search_found.clear();
    g_search = search;
}

// Toutes les 1500 images : sur combien la caméra de deux images successives était connue.
void report_camera(bool known) {
    static unsigned frames = 0;
    static unsigned found = 0;
    found += known ? 1 : 0;
    if (++frames == 1500) {
        const unsigned reads = g_camera_reads.exchange(0);
        diag::log("caméra : connue sur %u images sur %u (lectures %u, mémoire introuvable %u, contenu refusé %u, "
                  "lues au calcul %u)",
                  found, frames, reads, g_camera_unreadable.exchange(0), g_camera_rejected.exchange(0),
                  g_camera_at_dispatch.exchange(0));
        frames = found = 0;
        report_search(reads == 0);
    }
}

bool capture_requested() {
    static bool key_was_down = false;
    static ULONGLONG last_flag_check = 0;

    DWORD foreground = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    const bool key_down = foreground == GetCurrentProcessId() && (GetAsyncKeyState(VK_END) & 0x8000) != 0;
    const bool pressed = key_down && !key_was_down;
    key_was_down = key_down;
    if (pressed) {
        return true;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - last_flag_check >= 500) {
        last_flag_check = now;
        // La suppression réussit seulement si le fichier existe ; on ne touche au disque que s'il est là.
        const std::wstring flag = diag::directory() + L"nier_fsr_capture.flag";
        return diag::file_watch::exists(flag) && DeleteFileW(flag.c_str()) != 0;
    }
    return false;
}

void write_report() {
    const std::wstring path = diag::directory() + L"nier_fsr_frame_" + std::to_wstring(++g_capture_index) + L".txt";
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || file == nullptr) {
        diag::log("capture : impossible d'écrire le relevé");
        return;
    }
    std::fwrite(g_report.data(), 1, g_report.size(), file);
    std::fclose(file);
    inventory::write(diag::directory(), g_capture_index);
    diag::log("capture %d écrite (%zu octets)", g_capture_index, g_report.size());
}

}  // namespace

void on_device(ID3D12Device* device) {
    diag::file_watch::exists(diag::directory() + L"nier_fsr_capture.flag");  // surveillé dès maintenant
    g_device = device;
    framegen::set_work_marker(&mark_plugin_work);
    g_rtv_increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    hooks::patch_vtable(device, slot::kDeviceCreateGraphicsPipelineState,
                        reinterpret_cast<void*>(&create_pipeline_hook));
    hooks::patch_vtable(device, slot::kDeviceCreateCommandList, reinterpret_cast<void*>(&create_list_hook));
    hooks::patch_vtable(device, slot::kDeviceCreateRenderTargetView, reinterpret_cast<void*>(&create_rtv_hook));
    hooks::patch_vtable(device, slot::kDeviceCreateDepthStencilView, reinterpret_cast<void*>(&create_dsv_hook));
    ID3D12Device4* device4 = nullptr;
    if (SUCCEEDED(device->QueryInterface(__uuidof(ID3D12Device4), reinterpret_cast<void**>(&device4)))) {
        hooks::patch_vtable(device4, slot::kDeviceCreateCommandList1, reinterpret_cast<void*>(&create_list1_hook));
        device4->Release();
    }
    read_region_flag();
    shadow_census::on_device(device);
    hidden_census::on_device(device);
    shadow_trim::on_device(device, menu::shadow_trim_enabled());
    hidden_skip::on_device(device);
    inventory::install(device, &tracked_name);
    pass_swap::on_device(device);  // après l'inventaire, qui garde sa propre interception des vues s'il est actif
    shadow_once::on_device(device);  // après les deux : chacun la prévient des vues s'il a pris la case
    // Sans effet si l'inventaire a déjà pris la case : son accroche prévient compute_region elle aussi.
    hooks::patch_vtable(device, slot::kDeviceCreateComputePipelineState, reinterpret_cast<void*>(&compute_pipeline_hook));
    if (inventory::active()) {
        mip_bias::set_root_observer(&inventory::on_root_signature);
    }
}

void on_queue(ID3D12CommandQueue* queue) {
    if (g_queue != queue) {
        queue->AddRef();
        if (g_queue) {
            g_queue->Release();
        }
        g_queue = queue;
    }
    hooks::patch_vtable(queue, slot::kQueueExecuteCommandLists, reinterpret_cast<void*>(&execute_hook));
}

void on_swap_chain(IDXGISwapChain* chain) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(chain->GetDesc(&desc))) {
        return;
    }
    g_width = desc.BufferDesc.Width;
    g_height = desc.BufferDesc.Height;
    for (UINT i = 0; i < desc.BufferCount; ++i) {
        ID3D12Resource* buffer = nullptr;
        if (SUCCEEDED(chain->GetBuffer(i, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&buffer)))) {
            const std::unique_lock lock(g_registry_mutex);
            g_resources[buffer] = Texture{text("BACKBUFFER%u", i)};
            // Aucune référence gardée : le jeu doit pouvoir redimensionner la swap chain.
            buffer->Release();
        }
    }
}

void on_texture(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc) {
    const std::unique_lock lock(g_registry_mutex);
    g_resources[resource] = Texture{text("T%03d %s", g_next_resource++, describe_desc(desc).c_str()), desc};
}

void on_buffer(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc) {
    constants::on_buffer(resource, desc);
    shadow_census::on_buffer(resource, desc);
    shadow_trim::on_buffer(resource, desc);
    D3D12_HEAP_PROPERTIES heap{};
    if (inventory::active() && SUCCEEDED(resource->GetHeapProperties(&heap, nullptr))) {
        inventory::on_buffer(resource->GetGPUVirtualAddress(), desc.Width, heap.Type);
    }
}

void mark_plugin_work(ID3D12GraphicsCommandList* list, const char* label) {
    if (list && g_passtime_on.load() && inventory::active() && g_frame_number.load() == 1) {
        passtime::mark(list, label);
    }
}

// Sans FSR ni génération d'images, les interceptions des command lists du jeu ne servent à rien :
// elles sont rendues au jeu, dont les appels ne passent plus par nous (notes/bench/b4.md, « The plugin's own CPU
// cost »). Elles restent pour la recherche (inventaire, capture, vue de diagnostic) et avec nier_fsr_keephooks.flag,
// pour comparer. Une capture lancée pendant qu'elles sont rendues commence par une image incomplète.
diag::Flag g_keep_hooks{L"nier_fsr_keephooks.flag"};

void update_list_hooks() {
    static bool on = true;
    static unsigned frames = 0;
    const bool wanted = fsr_control::needed() || recording() || inventory::active() ||
                        view::mode() != view::Mode::Off || g_keep_hooks.read() || pass_cost::running() ||
                        shadow_census::enabled() || hidden_census::busy() ||
                        diag::file_watch::exists(diag::directory() + L"nier_fsr_capture.flag");
    if (wanted != on) {
        const hooks::GroupSwitch done = hooks::set_group_active(hooks::kListGroup, wanted);
        on = wanted;
        shadow_trim::forget_all();
        shadow_once::forget_all();
        diag::log("interceptions des command lists : %s (%u cases réécrites, %u laissées à un autre outil)",
                  wanted ? "reprises" : "rendues au jeu", done.switched, done.kept);
    }
    if (++frames == 1500) {
        frames = 0;
        const diag::hook_cost::Totals cost = diag::hook_cost::take();
        diag::log("coût du plugin sur 1500 images : %.0f appels interceptés par image, environ %.3f ms de processeur "
                  "par image (interceptions %s)",
                  static_cast<double>(cost.calls) / 1500.0, cost.sampled_ms / 1500.0,
                  on ? "actives" : "rendues au jeu");
        const shadow_cache::Counts shadows = shadow_cache::take();
        if (shadows.skipped_frames || shadows.moving_frames || shadows.failed) {
            diag::log("ombres : une cascade lointaine gardée dans %u images sur 1500 (%u dessins en moins) ; caméra trop "
                      "rapide %u fois, matrices non remplacées %u fois",
                      shadows.skipped_frames, shadows.skipped_draws, shadows.moving_frames, shadows.failed);
        }
        if (const hidden_skip::Counts hidden = hidden_skip::take(); hidden.asked || hidden.unknown) {
            diag::log("saut des objets cachés sur 1500 images, par image : %.0f questions, %.0f dessins de la scène sous "
                      "condition, %.0f sans réponse, %.0f objets en double",
                      static_cast<double>(hidden.asked) / 1500.0, static_cast<double>(hidden.conditional) / 1500.0,
                      static_cast<double>(hidden.unknown) / 1500.0, static_cast<double>(hidden.twins) / 1500.0);
            if (hidden.checked) {
                diag::log("saut des objets cachés, vérification : %llu dessins relus, %llu à sauter, dont %llu visibles "
                          "(erreurs)",
                          static_cast<unsigned long long>(hidden.checked),
                          static_cast<unsigned long long>(hidden.hidden),
                          static_cast<unsigned long long>(hidden.wrong));
            }
        }
        if (const shadow_once::Counts once = shadow_once::take(); once.alone || once.skipping || once.failed) {
            diag::log("ombres écrites une fois sur 1500 images, par image : %.0f dessins sans la copie, %.0f comme le jeu, "
                      "%.0f lectures de la profondeur ; %u vues connues ; %llu ouvertures en tout%s",
                      static_cast<double>(once.alone) / 1500.0, static_cast<double>(once.untouched) / 1500.0,
                      static_cast<double>(once.readers) / 1500.0, once.views,
                      static_cast<unsigned long long>(once.openings), once.failed ? " ; COUPÉ" : "");
        }
        if (shadow_trim::ready()) {
            const shadow_trim::Counts trim = shadow_trim::take();
            diag::log("tri des ombres sur 1500 images, par image : %.0f dessins testés, %.0f sautés (%.2f M indices) ; "
                      "tri de l'image : %.0f testés, %.0f sautés (%.2f M indices) ; "
                      "objets : %zu connus, %zu refusés, %zu en attente, %u oubliés, %u remesurés%s",
                      static_cast<double>(trim.shadows.tested) / 1500.0,
                      static_cast<double>(trim.shadows.skipped) / 1500.0,
                      static_cast<double>(trim.shadows.indices) / 1.5e9, static_cast<double>(trim.view.tested) / 1500.0,
                      static_cast<double>(trim.view.skipped) / 1500.0, static_cast<double>(trim.view.indices) / 1.5e9,
                      trim.known, trim.refused, trim.waiting, trim.forgotten,
                      trim.rechecked, trim.broken ? " ; TRI COUPÉ" : "");
            if (trim.lean_ready || trim.lean_draws) {
                diag::log("modèles allégés sur 1500 images, par image : %.0f dessins, %.2f M indices au lieu de %.2f ; "
                          "%zu prêts, %zu refusés, %zu sans place, %u places reprises, %.0f Mo",
                          static_cast<double>(trim.lean_draws) / 1500.0, static_cast<double>(trim.lean_after) / 1.5e9,
                          static_cast<double>(trim.lean_before) / 1.5e9, trim.lean_ready, trim.lean_refused,
                          trim.lean_starved, trim.lean_evicted,
                          static_cast<double>(trim.lean_bytes) / 1048576.0);
            }
        }
    }
}

void on_present(IDXGISwapChain* chain) {
    check_view_key();
#if NIER_FSR_BENCH
    bench::gpu_gaps::on_present();
#endif
    fsr_control::on_present(g_queue);
    shadow_cache::on_present(menu::half_rate_shadows_enabled());
    pass_cost::on_present();
    shadow_census::on_present(g_queue);
    hidden_census::on_present(g_queue);
    const pass_cost::Trims trims = pass_cost::trims();
    const shadow_trim::Measured trimming{trims.shadows, trims.view, trims.lean, trims.any_view, trims.any_lean};
    shadow_trim::on_present(g_queue, menu::shadow_trim_enabled(), pass_cost::running() ? &trimming : nullptr,
                            menu::lean_meshes_enabled());
    hidden_skip::on_present(pass_cost::running() ? &trims.hidden : nullptr, g_queue);
    shadow_once::on_present(menu::shadow_once_enabled(), pass_cost::running() ? &trims.once : nullptr);
    update_list_hooks();
    update_variants();
    camera::end_frame();
    float reprojection[16];
    const bool known = camera::frame_reprojection(reprojection);
    report_camera(known);
    if (view::mode() != view::Mode::Off) {
        view::render(chain, g_queue, known ? reprojection : nullptr);
    }
    if (g_readback_wait > 0 && --g_readback_wait == 0) {
        dump::write(g_capture_index);
        constants::write(g_capture_index);
    }
    bool finish_passtime = false;
    switch (g_state.load()) {
        case State::Idle:
            if (g_readback_wait == 0 && g_device && capture_requested()) {
                dump::begin(g_device);
                constants::begin();
                inventory::begin();
                g_passtime_on = GetFileAttributesW((diag::directory() + L"nier_fsr_passtime.flag").c_str()) !=
                                INVALID_FILE_ATTRIBUTES;
                g_frame_number = 0;
                const std::lock_guard lock(g_lists_mutex);
                g_lists.clear();
                g_report.clear();
                g_frames_left = kCapturedFrames;
                g_state = State::Armed;
                diag::log("capture demandée");
            }
            break;
        case State::Armed: {
            // Les listes enregistrées depuis le Present précédent sont complètes : on commence à écrire.
            on_swap_chain(chain);
            const std::lock_guard lock(g_lists_mutex);
            g_report += "==== image ====\n";
            ++g_frame_number;  // à partir d'ici les listes appartiennent à des images entières
            g_state = State::Writing;
            break;
        }
        case State::Writing: {
            const std::lock_guard lock(g_lists_mutex);
            g_report += "==== Present ====\n";
            ++g_frame_number;
            // Hors du verrou des listes : exécuter notre liste repasse par execute_hook, qui le prend aussi.
            finish_passtime = g_passtime_on.load() && g_frame_number.load() == 2;
            if (--g_frames_left == 0) {
                g_state = State::Idle;
                write_report();
                g_readback_wait = kReadbackDelay;
                g_lists.clear();
                g_report.clear();
            }
            break;
        }
    }
    if (finish_passtime) {
        passtime::finish(g_device, g_queue, diag::directory(), g_capture_index);
    }
}

}  // namespace capture
