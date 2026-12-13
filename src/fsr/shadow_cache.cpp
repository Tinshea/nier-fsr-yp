#include "fsr/shadow_cache.h"

#include <wrl/client.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "capture/constants.h"
#include "diag/log.h"
#include "fsr/shadow_schedule.h"

namespace shadow_cache {
namespace {

using shadow_schedule::kCascades;
using shadow_schedule::kFloats;

diag::Flag g_flag{L"nier_fsr_fullshadows.flag"};
std::atomic<bool> g_enabled{false};

std::atomic<ID3D12Resource*> g_color{nullptr};  // texture des ombres reconnue
std::atomic<ID3D12Resource*> g_depth{nullptr};
std::atomic<UINT> g_size{0};

// Emplacements du bloc des ombres dans la signature du jeu : cb10 des vertex et des pixel shaders.
constexpr UINT kRoots[] = {10, 24};
// Adresses différentes examinées par image : le bloc n'en a qu'une, les autres contenus de ces emplacements sont peu
// nombreux.
constexpr unsigned kChecked = 32;
// Copies : une par image au plus, bien plus que les images en attente sur la carte.
constexpr UINT kSlot = 512;
constexpr UINT kSlots = 64;
static_assert(kSlot >= kFloats * sizeof(float));

std::mutex g_mutex;  // protège ce qui suit
shadow_schedule::Schedule g_schedule;
std::atomic<unsigned> g_spared{0};  // écrit sous le verrou, lu sans : effacements de l'image qui ont épargné la cascade : 1 couleur, 2 profondeur
struct Seen {
    D3D12_GPU_VIRTUAL_ADDRESS from, to;
};
Seen g_seen[kChecked];
unsigned g_seen_count = 0;
Microsoft::WRL::ComPtr<ID3D12Resource> g_copies;
unsigned char* g_copies_data = nullptr;
bool g_copies_failed = false;
UINT g_next_copy = 0;
Counts g_counts;
std::atomic<bool> g_kept{false};  // écrit sans le verrou : des dessins ont été sautés dans l'image en cours
bool g_replaced = false;  // et le bloc a été remplacé

std::atomic<unsigned> g_skipped_draws{0};
// Change à chaque image, sous le verrou : ce qu'un fil a gardé pour lui ne vaut que pour la même.
std::atomic<unsigned> g_generation{1};

// Cascade gardée dans l'image en cours, 0 si aucune : lu à chaque dessin sans verrou.
std::atomic<unsigned> g_skip{0};

struct List {
    bool atlas = false;
    unsigned cascade = kCascades;  // kCascades : aucune
    unsigned drawn = 0;            // cascades déjà signalées comme dessinées...
    unsigned generation = 0;       // ... dans cette image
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

// Dernière réponse de on_cbv à ce fil, par emplacement.
struct Answer {
    unsigned generation = 0;
    D3D12_GPU_VIRTUAL_ADDRESS from = 0, to = 0;
};
thread_local Answer t_answers[2];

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

// Tampon de nos copies, créé au premier besoin. g_mutex est tenu.
bool make_copies(ID3D12GraphicsCommandList* list) {
    if (g_copies || g_copies_failed) {
        return g_copies != nullptr;
    }
    g_copies_failed = true;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(list->GetDevice(IID_PPV_ARGS(&device)))) {
        return false;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kSlot * kSlots;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* data = nullptr;
    const D3D12_RANGE nothing{0, 0};
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                               nullptr, IID_PPV_ARGS(&g_copies))) ||
        FAILED(g_copies->Map(0, &nothing, &data))) {
        g_copies.Reset();
        diag::log("ombres : tampon des matrices impossible à créer, ombres lointaines à chaque image");
        return false;
    }
    g_copies_data = static_cast<unsigned char*>(data);
    g_copies_failed = false;
    return true;
}

}  // namespace

bool enabled() { return g_enabled.load(std::memory_order_relaxed); }

void on_present(bool wanted) {
    const bool on = wanted && !g_flag.read();
    if (on != g_enabled.exchange(on)) {
        diag::log("ombres : cascades lointaines %s", on ? "à tour de rôle" : "à chaque image");
    }
    const std::lock_guard lock(g_mutex);
    if (g_kept && !g_replaced) {
        ++g_counts.failed;
    }
    g_kept = g_replaced = false;
    g_schedule.next_frame(on && g_color.load() != nullptr && g_copies != nullptr);
    g_skip = g_schedule.skip();
    g_spared = 0;
    g_seen_count = 0;
    g_generation.fetch_add(1);
    if (g_schedule.skip()) {
        ++g_counts.skipped_frames;
    } else if (on && g_schedule.moving()) {
        ++g_counts.moving_frames;
    }
}

void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth) {
    if (!enabled()) {
        return;
    }
    UINT size = 0;
    List& state = list_of(list);
    state.atlas = is_atlas(color, depth, size);
    state.cascade = kCascades;
    if (state.atlas) {
        g_depth = depth;
        g_size = size;
        if (g_color.exchange(color) != color) {
            diag::log("ombres : texture des cascades reconnue (%ux%u)", size, size);
        }
    }
}

void on_viewport(const void* list, const D3D12_VIEWPORT& viewport) {
    if (!enabled()) {
        return;
    }
    List& state = list_of(list);
    if (!state.atlas) {
        return;
    }
    const float half = static_cast<float>(g_size.load()) / 2.0f;
    const bool right = viewport.TopLeftX == half, low = viewport.TopLeftY == half;
    const bool quarter = viewport.Width == half && viewport.Height == half && (right || viewport.TopLeftX == 0) &&
                         (low || viewport.TopLeftY == 0);
    state.cascade = quarter ? (right ? 1u : 0u) + (low ? 2u : 0u) : kCascades;
}

bool skip_draw(const void* list) {
    if (!enabled()) {
        return false;
    }
    List& state = list_of(list);
    if (state.cascade < shadow_schedule::kFirst || state.cascade >= kCascades) {
        return false;
    }
    const unsigned bit = 1u << state.cascade;
    // Seulement si l'effacement a épargné la couleur et la profondeur : sinon l'ombre gardée n'existe plus.
    if ((g_skip.load(std::memory_order_relaxed) & bit) && g_spared.load(std::memory_order_relaxed) == 3) {
        g_skipped_draws.fetch_add(1, std::memory_order_relaxed);
        if (!g_kept.load(std::memory_order_relaxed)) g_kept = true;
        return true;
    }
    // Le verrou une fois par cascade et par image, pas à chaque dessin.
    if (state.generation != g_generation.load() || !(state.drawn & bit)) {
        const std::lock_guard lock(g_mutex);
        const unsigned now = g_generation.load();
        if (state.generation != now) state.drawn = 0;
        state.generation = now;
        state.drawn |= bit;
        g_schedule.on_drawn(state.cascade);
    }
    return false;
}

unsigned clear_rects(ID3D12Resource* resource, UINT count, D3D12_RECT (&rects)[3]) {
    const unsigned skip = g_skip.load(std::memory_order_relaxed);
    if (!skip || count != 0 || !resource) {
        return 0;
    }
    const bool color = resource == g_color.load();
    if (!color && resource != g_depth.load()) {
        return 0;
    }
    {
        const std::lock_guard lock(g_mutex);
        g_spared |= color ? 1u : 2u;
    }
    const LONG half = static_cast<LONG>(g_size.load()) / 2;
    unsigned filled = 0;
    for (unsigned c = 0; c < kCascades; ++c) {
        if (!(skip & (1u << c)) && filled < 3) {
            const LONG x = (c & 1) ? half : 0, y = (c & 2) ? half : 0;
            rects[filled++] = {x, y, x + half, y + half};
        }
    }
    return filled;
}

D3D12_GPU_VIRTUAL_ADDRESS on_cbv(ID3D12GraphicsCommandList* list, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    if ((root != kRoots[0] && root != kRoots[1]) || !enabled() || !address) {
        return address;
    }
    // Branché des centaines de fois par image avec la même adresse : la réponse ne change pas pendant une image.
    Answer& answer = t_answers[root == kRoots[0] ? 0 : 1];
    if (answer.from == address && answer.generation == g_generation.load()) {
        return answer.to;
    }
    const std::lock_guard lock(g_mutex);
    for (unsigned i = 0; i < g_seen_count; ++i) {
        if (g_seen[i].from == address) {
            answer = {g_generation.load(), address, g_seen[i].to};
            return g_seen[i].to;
        }
    }
    if (g_seen_count == kChecked) {
        return address;
    }
    D3D12_GPU_VIRTUAL_ADDRESS to = address;
    float game[kFloats];
    float ours[kFloats];
    if (capture::constants::read(address, game, sizeof(game)) && shadow_schedule::is_block(game) &&
        make_copies(list) && g_schedule.on_block(game, ours)) {
        const UINT64 offset = static_cast<UINT64>(g_next_copy) * kSlot;
        g_next_copy = (g_next_copy + 1) % kSlots;
        std::memcpy(g_copies_data + offset, ours, sizeof(ours));
        g_replaced = true;
        to = g_copies->GetGPUVirtualAddress() + offset;
    }
    g_seen[g_seen_count++] = {address, to};
    answer = {g_generation.load(), address, to};
    return to;
}

void on_list_reset(const void* list) { list_of(list) = List{}; }

Counts take() {
    const std::lock_guard lock(g_mutex);
    Counts counts = g_counts;
    counts.skipped_draws = g_skipped_draws.exchange(0);
    g_counts = {};
    return counts;
}

}  // namespace shadow_cache
