#include "fsr/shadow_once.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "capture/shader_patch.h"
#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/pipeline_memo.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace shadow_once {
namespace {

namespace slot = hooks::slot;

using SrvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
                                       D3D12_CPU_DESCRIPTOR_HANDLE);
using UavFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, ID3D12Resource*,
                                       const D3D12_UNORDERED_ACCESS_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using TargetsFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                           const D3D12_CPU_DESCRIPTOR_HANDLE*);

constexpr uint64_t kSolid = 0x22da10b4f9af267c;   // n'écrit que la copie : plus de pixel shader du tout
constexpr uint64_t kCutout = 0xf9190aacf989b6fb;  // écarte des pixels (feuillage) : gardé, sans cible
constexpr uint64_t kReader = 0x174bec2e559b1339;  // surfaces transparentes
constexpr UINT kLeastSide = 2048;
constexpr D3D12_RESOURCE_STATES kRead =
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

ID3D12Device* g_device = nullptr;

// Vues possibles de la copie : textures carrées R32F où l'on peut dessiner. Les adresses servent à comparer ; une vue
// n'est réécrite que si sa texture est la cible branchée à cet instant, donc vivante.
struct View {
    SIZE_T handle;
    const void* resource;
    D3D12_SHADER_RESOURCE_VIEW_DESC desc;
};
std::mutex g_mutex;  // les vues et l'état ci-dessous
std::vector<View> g_views;
std::atomic<unsigned> g_view_count{0};
ID3D12Resource* g_color = nullptr;  // dernières textures des cascades branchées
ID3D12Resource* g_depth = nullptr;
bool g_redirected = false;  // les vues de g_color montrent g_depth
unsigned g_since = 0;       // images depuis le dernier changement
std::atomic<bool> g_wanted{false};         // demandé
std::atomic<bool> g_want_redirect{false};  // ce que les vues doivent montrer aux prochaines ombres
std::atomic<bool> g_skipping{false};       // la copie n'est plus écrite
std::atomic<bool> g_failed{false};
std::atomic<const void*> g_now_color{nullptr}, g_now_depth{nullptr};  // les mêmes que g_color et g_depth, sans verrou
std::atomic<bool> g_now_redirected{false};
std::atomic<UINT> g_depth_state{0};     // état réel de la profondeur
std::atomic<bool> g_opened{false};      // état élargi par nous, que le jeu ne connaît pas
std::atomic<bool> g_opening_logged{false};
std::atomic<uint64_t> g_openings{0};

struct Pipeline {
    ID3D12PipelineState* alone = nullptr;   // dessin d'ombre sans la copie
    ID3D12PipelineState* reader = nullptr;  // lecture de la profondeur, décalage rendu
};
std::shared_mutex g_pipelines_mutex;
std::unordered_map<const void*, Pipeline> g_pipelines;
std::atomic<unsigned> g_pipelines_version{1};

std::atomic<uint64_t> g_alone{0}, g_untouched{0}, g_readers{0};
std::atomic<unsigned> g_period{0};

struct List {
    bool atlas = false;       // cascades, sans la copie
    bool color_bound = true;  // la copie est quand même branchée en ce moment
    D3D12_CPU_DESCRIPTOR_HANDLE color{}, depth{};
    unsigned period = 0;
};
thread_local std::unordered_map<const void*, List> t_lists;
thread_local const void* t_last_list = nullptr;  // la dernière servie est gardée sous la main
thread_local List* t_last = nullptr;

List& list_of(const void* list) {
    if (list != t_last_list) {
        t_last = &t_lists[list];
        t_last_list = list;
    }
    return *t_last;
}

Pipeline pipeline_of(const void* game) {
    struct Tag;
    const unsigned version = g_pipelines_version.load(std::memory_order_acquire);
    return thread_memo<Pipeline, Tag>().get(game, version, [](const void* pipeline) {
        const std::shared_lock lock(g_pipelines_mutex);
        const auto at = g_pipelines.find(pipeline);
        return at != g_pipelines.end() ? at->second : Pipeline{};
    });
}

bool is_copy(ID3D12Resource* resource) {
    const D3D12_RESOURCE_DESC d = resource->GetDesc();
    return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Format == DXGI_FORMAT_R32_FLOAT &&
           d.Width == d.Height && d.Width >= kLeastSide && d.DepthOrArraySize == 1 && d.SampleDesc.Count == 1 &&
           (d.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
}

bool is_atlas(ID3D12Resource* color, ID3D12Resource* depth) {
    if (!color || !depth || !is_copy(color)) return false;
    const D3D12_RESOURCE_DESC c = color->GetDesc(), d = depth->GetDesc();
    return d.Format == DXGI_FORMAT_R32_TYPELESS && d.Width == c.Width && d.Height == c.Height &&
           d.MipLevels == c.MipLevels && d.DepthOrArraySize == 1 && d.SampleDesc.Count == 1 &&
           !(d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
}

void write_view(const View& view, ID3D12Resource* resource) {
    hooks::original_of<SrvFn>(g_device, slot::kDeviceCreateShaderResourceView)(
        g_device, resource, &view.desc, D3D12_CPU_DESCRIPTOR_HANDLE{view.handle});
}

// g_mutex est tenu ; g_color et g_depth sont branchées en ce moment, donc vivantes. Faux si aucune vue n'est connue.
bool redirect_locked(bool to_depth) {
    unsigned changed = 0;
    for (const View& view : g_views) {
        if (view.resource == g_color) {
            write_view(view, to_depth ? g_depth : g_color);
            ++changed;
        }
    }
    if (!changed && to_depth) {
        static bool told = false;
        if (!told) diag::log("ombres écrites une fois : aucune vue de la copie connue, façon du jeu gardée");
        told = true;
        return false;
    }
    g_now_redirected = g_redirected = to_depth;
    g_since = 0;
    diag::log("ombres écrites une fois : %u vue(s) de la copie montrent %s", changed,
              to_depth ? "la profondeur" : "de nouveau la copie");
    return true;
}

void STDMETHODCALLTYPE srv_hook(ID3D12Device* self, ID3D12Resource* resource,
                                const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    hooks::original_cached<SrvFn>(self, slot::kDeviceCreateShaderResourceView)(self, resource, desc, handle);
    on_srv(self, resource, desc, handle);
}

void STDMETHODCALLTYPE uav_hook(ID3D12Device* self, ID3D12Resource* resource, ID3D12Resource* counter,
                                const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    hooks::original_cached<UavFn>(self, slot::kDeviceCreateUnorderedAccessView)(self, resource, counter, desc, handle);
    on_uav(handle);
}

// 1 : oui, 0 : non, -1 : rien de demandé.
constexpr int kNothing = -1, kOff = 0, kOn = 1, kMenu = 2;
int read_command() {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\shadowonce.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return kNothing;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return kNothing;  // déjà prise : la surveillance répond avec un peu de retard
    return word == "on" ? kOn : word == "off" ? kOff : word == "menu" ? kMenu : kNothing;
}

}  // namespace

void on_device(ID3D12Device* device) {
    g_device = device;
    hooks::patch_vtable(device, slot::kDeviceCreateShaderResourceView, reinterpret_cast<void*>(&srv_hook));
    hooks::patch_vtable(device, slot::kDeviceCreateUnorderedAccessView, reinterpret_cast<void*>(&uav_hook));
}

void on_srv(ID3D12Device* device, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
            D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    const bool copy = resource && (!desc || (desc->Format == DXGI_FORMAT_R32_FLOAT &&
                                             desc->ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D)) &&
                      is_copy(resource);
    if (!copy) {
        on_uav(handle);  // place peut-être reprise à une vue connue
        return;
    }
    View view{handle.ptr, resource, {}};
    if (desc) {
        view.desc = *desc;
    } else {
        view.desc.Format = DXGI_FORMAT_R32_FLOAT;
        view.desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.desc.Texture2D.MipLevels = resource->GetDesc().MipLevels;
    }
    const std::lock_guard lock(g_mutex);
    std::erase_if(g_views, [&](const View& old) { return old.handle == handle.ptr; });
    g_views.push_back(view);
    g_view_count = static_cast<unsigned>(g_views.size());
    if (g_redirected && resource == g_color && device == g_device) write_view(view, g_depth);
}

void on_uav(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    if (g_view_count.load(std::memory_order_relaxed) == 0) return;
    const std::lock_guard lock(g_mutex);
    std::erase_if(g_views, [&](const View& old) { return old.handle == handle.ptr; });
    g_view_count = static_cast<unsigned>(g_views.size());
}

void on_pipeline(ID3D12Device* device, ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                 uint64_t pixel_print) {
    const bool shadow = (pixel_print == kSolid || pixel_print == kCutout) && desc.NumRenderTargets == 1 &&
                        desc.RTVFormats[0] == DXGI_FORMAT_R32_FLOAT && desc.DepthStencilState.DepthEnable &&
                        desc.StreamOutput.NumEntries == 0;
    if (!shadow && pixel_print != kReader) return;
    // Celle d'avant notre interception, si elle existe : les pipelines du plugin ne doivent pas y repasser.
    const auto original = hooks::original_of<CreateFn>(device, slot::kDeviceCreateGraphicsPipelineState);
    const auto create = [&](const D3D12_GRAPHICS_PIPELINE_STATE_DESC& with, ID3D12PipelineState** out) {
        return original ? original(device, &with, IID_PPV_ARGS(out))
                        : device->CreateGraphicsPipelineState(&with, IID_PPV_ARGS(out));
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC changed = desc;
    changed.CachedPSO = {};
    std::vector<uint8_t> code;
    Pipeline made;
    if (shadow) {
        if (pixel_print == kSolid) changed.PS = {};
        changed.NumRenderTargets = 0;
        changed.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
    } else if (capture::shader_patch::bias_shadow_compare(desc.PS.pShaderBytecode, desc.PS.BytecodeLength, kBias, code)) {
        changed.PS = {code.data(), code.size()};
    } else {
        diag::log("ombres écrites une fois : shader des surfaces transparentes non retouché");
        return;
    }
    ID3D12PipelineState* twin = nullptr;
    if (const HRESULT result = create(changed, &twin); FAILED(result)) {
        diag::log("ombres écrites une fois : pipeline refusé (0x%08x)", static_cast<unsigned>(result));
        return;
    }
    (shadow ? made.alone : made.reader) = twin;
    pipeline->AddRef();  // l'adresse ne doit pas être réutilisée par un autre pipeline
    {
        const std::unique_lock lock(g_pipelines_mutex);
        g_pipelines[pipeline] = made;
    }
    g_pipelines_version.fetch_add(1, std::memory_order_release);
}

bool active() {
    return g_wanted.load(std::memory_order_relaxed) || g_now_redirected.load(std::memory_order_relaxed) ||
           g_opened.load(std::memory_order_relaxed);
}

void on_list_reset(const void* list) { list_of(list) = List{}; }

bool on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth,
                const D3D12_CPU_DESCRIPTOR_HANDLE* color_view, const D3D12_CPU_DESCRIPTOR_HANDLE* depth_view) {
    List& state = list_of(list);
    state = List{};
    if (!color_view || !depth_view) return false;
    const bool same = color && color == g_now_color.load() && depth == g_now_depth.load();
    if (!same && !is_atlas(color, depth)) return false;
    {
        const std::lock_guard lock(g_mutex);
        if (color != g_color || depth != g_depth) {
            // Nouvelles textures (réglage changé) : on recommence. Les vues des anciennes disparaissent avec elles.
            g_skipping = false;
            g_now_redirected = g_redirected = false;
            g_since = 0;
            g_now_color = g_color = color;
            g_now_depth = g_depth = depth;
            g_depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            g_opened = false;
        }
        if (const bool wanted = g_want_redirect.load(); wanted != g_redirected) redirect_locked(wanted);
    }
    if (!g_skipping.load()) return false;
    state = {true, false, *color_view, *depth_view, g_period.load()};
    return true;
}

bool skip_clear(const void* resource) {
    return g_skipping.load(std::memory_order_relaxed) && resource && resource == g_now_color.load();
}

const std::vector<D3D12_RESOURCE_BARRIER>* on_barriers(UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    const void* color = g_now_color.load(std::memory_order_relaxed);
    const void* depth = g_now_depth.load(std::memory_order_relaxed);
    if (!barriers || !color) return nullptr;
    bool ours = false;
    for (UINT i = 0; i < count && !ours; ++i) {
        ours = barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
               (barriers[i].Transition.pResource == depth || barriers[i].Transition.pResource == color);
    }
    if (!ours) return nullptr;

    thread_local std::vector<D3D12_RESOURCE_BARRIER> out;
    out.clear();
    bool changed = false;
    size_t own = SIZE_MAX;  // la barrière de la profondeur dans ce lot
    UINT read = 0;          // lectures de la copie ouvertes par ce lot
    for (UINT i = 0; i < count; ++i) {
        D3D12_RESOURCE_BARRIER b = barriers[i];
        if (b.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && b.Transition.pResource == color) {
            read |= b.Transition.StateAfter & kRead;
        } else if (b.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && b.Transition.pResource == depth) {
            if (g_opened.load()) {
                // Le jeu la croit dans l'état d'avant notre ouverture.
                changed = true;
                const D3D12_RESOURCE_STATES after = b.Transition.StateAfter, now = static_cast<D3D12_RESOURCE_STATES>(g_depth_state.load());
                if (after && (after & ~now) == 0) continue;  // déjà permis : rien à faire
                b.Transition.StateBefore = now;
                g_opened = false;
            }
            g_depth_state = b.Transition.StateAfter;
            own = out.size();
        }
        out.push_back(b);
    }
    const UINT state = g_depth_state.load();
    if (g_now_redirected.load(std::memory_order_relaxed) && (state & read) != read) {
        if (state && (state & ~static_cast<UINT>(kRead)) == 0) {
            // La copie s'ouvre à une étape de plus que la profondeur (vu en jeu : 0xC0 contre 0x80) : on ouvre aussi la
            // profondeur, et on le défait à la prochaine demande du jeu.
            const auto open = static_cast<D3D12_RESOURCE_STATES>(state | read);
            if (own != SIZE_MAX) {
                out[own].Transition.StateAfter = open;
            } else {
                D3D12_RESOURCE_BARRIER b{};
                b.Transition = {static_cast<ID3D12Resource*>(const_cast<void*>(depth)), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                static_cast<D3D12_RESOURCE_STATES>(state), open};
                out.push_back(b);
            }
            g_depth_state = open;
            g_opened = changed = true;
            if (g_openings.fetch_add(1) == 0 && !g_opening_logged.exchange(true)) {
                diag::log("ombres écrites une fois : profondeur ouverte à une lecture de plus (0x%X, la copie demande 0x%X)", state, read);
            }
        } else {
            // La copie va être lue alors que la profondeur ne peut pas l'être : on rend tout au jeu, pour de bon.
            g_failed = true;
            g_want_redirect = g_skipping = false;
            const std::lock_guard lock(g_mutex);
            if (g_redirected) redirect_locked(false);
            diag::log("ombres écrites une fois : profondeur illisible quand la copie est lue (0x%X, il faut 0x%X), coupé", state, read);
        }
    }
    return changed ? &out : nullptr;
}

ID3D12PipelineState* choose(ID3D12GraphicsCommandList* list, ID3D12PipelineState* game) {
    const Pipeline known = pipeline_of(game);
    List& state = list_of(list);
    if (!state.atlas || state.period != g_period.load(std::memory_order_relaxed)) {
        if (!known.reader || !g_now_redirected.load(std::memory_order_relaxed)) return nullptr;
        g_readers.fetch_add(1, std::memory_order_relaxed);
        return known.reader;
    }
    const bool color = known.alone == nullptr;
    if (color != state.color_bound) {
        const auto original = hooks::original_cached<TargetsFn>(list, slot::kListOMSetRenderTargets);
        if (original) {
            original(list, color ? 1 : 0, color ? &state.color : nullptr, FALSE, &state.depth);
        } else {
            list->OMSetRenderTargets(color ? 1 : 0, color ? &state.color : nullptr, FALSE, &state.depth);
        }
        state.color_bound = color;
    }
    (color ? g_untouched : g_alone).fetch_add(1, std::memory_order_relaxed);
    return known.alone;
}

void on_present(bool setting, const bool* measured) {
    static int order = kMenu;
    if (const int asked = read_command(); asked != kNothing) {
        order = asked;
        diag::log("ombres écrites une fois : demande « %s »", order == kOn ? "on" : order == kOff ? "off" : "menu");
    }
    const bool wanted = (measured ? *measured : order == kOn || (order == kMenu && setting)) && !g_failed.load();
    g_wanted = wanted;
    const std::lock_guard lock(g_mutex);
    ++g_since;
    const bool skip = wanted && g_redirected && (g_skipping.load() || g_since > kMargin);
    if (skip != g_skipping.load()) {
        g_skipping = skip;
        g_since = 0;
        diag::log("ombres écrites une fois : %s", skip ? "la copie n'est plus écrite" : "la copie est de nouveau écrite");
    }
    if (wanted) {
        g_want_redirect = true;
    } else if (!g_redirected || g_since > kMargin) {
        g_want_redirect = false;
    }
}

void forget_all() { ++g_period; }

Counts take() {
    Counts out;
    out.alone = g_alone.exchange(0);
    out.untouched = g_untouched.exchange(0);
    out.readers = g_readers.exchange(0);
    out.openings = g_openings.exchange(0);
    out.views = g_view_count.load();
    out.skipping = g_skipping.load();
    out.failed = g_failed.load();
    return out;
}

}  // namespace shadow_once
