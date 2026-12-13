#include "fsr/hidden_skip.h"

#include <windows.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "capture/constants.h"
#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/list_state.h"

namespace hidden_skip {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kLeast = 3000;    // indices : les petits dessins coûtent moins que la question
constexpr UINT kQuestions = 1024;  // par image
constexpr UINT kBuffers = 4;     // un tampon de réponses par image, à tour de rôle : il est revenu à l'état commun
constexpr UINT kWorldRoot = 11;  // cb11 des vertex shaders : matrices de l'objet
constexpr UINT kNone = ~0u;
// Pixel shader de la pré-passe qui n'écarte aucun pixel. Celui du feuillage découpé (5e8c2c1a) en écarte : pas retenu.
constexpr uint64_t kPrepassPixel = 0x9197666cbe537b48;

ID3D12Device* g_device = nullptr;
ComPtr<ID3D12QueryHeap> g_heap;
std::array<ComPtr<ID3D12Resource>, kBuffers> g_answers;
std::atomic<bool> g_active{false};
std::atomic<bool> g_checking{false};  // actif, mais compte au lieu de sauter

struct Pipeline {
    Pass pass = Pass::None;
    uint64_t raster = 0;  // ce qui décide des pixels couverts : doit être le même dans les deux passes
};
struct Key {
    UINT64 indices;  // adresse du premier indice
    UINT count;
    INT base;
    std::array<uint32_t, 12> world;
    bool operator==(const Key&) const = default;
};
struct KeyHash {
    size_t operator()(const Key& key) const {
        uint64_t h = key.indices ^ static_cast<uint64_t>(key.count) << 32 ^ static_cast<uint32_t>(key.base);
        for (const uint32_t w : key.world) h = (h ^ (h >> 29) ^ w) * 0x9E3779B97F4A7C15ull;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};
struct Answer {
    UINT query;  // kNone : objet vu deux fois, pas de réponse sûre
    uint64_t raster;
};

std::mutex g_mutex;  // tout ce qui suit
std::unordered_map<const void*, Pipeline> g_pipelines;
// L'image en cours d'enregistrement.
struct Frame {
    std::unordered_map<Key, Answer, KeyHash> answers;
    const void* depth = nullptr;
    DWORD thread = 0;
    UINT used = 0;
    UINT buffer = 0;
    bool resolved = false, scene = false;
} g_frame;
Counts g_counts;

// Vérification : une seconde question autour de chaque dessin de la scène qui a une réponse. Les deux réponses sont
// recopiées vers le processeur au Present, puis relues quand la carte a fini.
struct Check {
    struct Turn {
        ComPtr<ID3D12CommandAllocator> allocator;
        std::vector<UINT> answers;  // pour chaque question de la scène, celle de la pré-passe
        UINT buffer = 0;
        UINT64 value = 0;  // attendue sur `fence` ; 0 : libre
    };
    std::array<Turn, kBuffers> turns;
    ComPtr<ID3D12QueryHeap> heap;
    ComPtr<ID3D12Resource> readback;
    const UINT64* data = nullptr;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    UINT turn = 0;
} g_check;

struct List {
    Pass pass = Pass::None;
    const void* depth = nullptr;
    D3D12_INDEX_BUFFER_VIEW indices{};
    bool theirs = false;  // le jeu a sa propre condition
    unsigned period = 0;  // période d'activité où elle a été suivie
};
thread_local std::unordered_map<const void*, List> t_lists;
std::atomic<unsigned> g_period{0};
thread_local UINT t_query = kNone;
thread_local bool t_conditional = false;
thread_local UINT t_check = kNone;

// Ce qui a été noté avant une coupure ne vaut plus rien.
List& list_of(const void* list) {
    List& now = t_lists[list];
    if (const unsigned period = g_period.load(std::memory_order_relaxed); now.period != period) {
        now = List{};
        now.period = period;
    }
    return now;
}

void next_frame_locked() {
    g_frame.answers.clear();
    g_frame.thread = 0;
    g_frame.used = 0;
    if (g_frame.resolved) g_frame.buffer = (g_frame.buffer + 1) % kBuffers;
    g_frame.resolved = g_frame.scene = false;
}

uint64_t raster_of(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    const D3D12_RASTERIZER_DESC& r = desc.RasterizerState;
    uint32_t bias[2];
    std::memcpy(&bias[0], &r.DepthBiasClamp, 4);
    std::memcpy(&bias[1], &r.SlopeScaledDepthBias, 4);
    uint64_t h = 14695981039346656037ull;
    for (const uint64_t v : {static_cast<uint64_t>(r.FillMode), static_cast<uint64_t>(r.CullMode),
                             static_cast<uint64_t>(r.FrontCounterClockwise != 0), static_cast<uint64_t>(r.DepthBias),
                             static_cast<uint64_t>(bias[0]), static_cast<uint64_t>(bias[1]),
                             static_cast<uint64_t>(r.DepthClipEnable != 0), static_cast<uint64_t>(r.ForcedSampleCount),
                             static_cast<uint64_t>(r.ConservativeRaster), static_cast<uint64_t>(desc.SampleMask),
                             static_cast<uint64_t>(desc.SampleDesc.Count),
                             static_cast<uint64_t>(desc.PrimitiveTopologyType)}) {
        h = (h ^ v) * 1099511628211ull;
    }
    return h;
}

bool create() {
    if (g_heap) return true;
    if (!g_device) return false;
    const list_state::Ours ours;
    const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_OCCLUSION, kQuestions, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kQuestions * sizeof(UINT64);
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (ComPtr<ID3D12Resource>& answers : g_answers) {
        if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                     nullptr, IID_PPV_ARGS(&answers)))) {
            return false;
        }
    }
    return SUCCEEDED(g_device->CreateQueryHeap(&queries, IID_PPV_ARGS(&g_heap)));
}

bool create_check() {
    if (g_check.data) return true;
    const list_state::Ours ours;
    const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_OCCLUSION, kQuestions * kBuffers, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = 2 * kQuestions * kBuffers * sizeof(UINT64);  // par tour : la scène, puis la pré-passe
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (Check::Turn& turn : g_check.turns) {
        if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&turn.allocator)))) {
            return false;
        }
    }
    void* data = nullptr;
    if (FAILED(g_device->CreateQueryHeap(&queries, IID_PPV_ARGS(&g_check.heap))) ||
        FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&g_check.readback))) ||
        FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_check.turns[0].allocator.Get(), nullptr,
                                           IID_PPV_ARGS(&g_check.list))) ||
        FAILED(g_check.list->Close()) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_check.fence))) ||
        FAILED(g_check.readback->Map(0, nullptr, &data))) {
        return false;
    }
    g_check.data = static_cast<const UINT64*>(data);
    return true;
}

// Au Present : envoie la recopie de l'image finie, et relit les tours que la carte a rendus.
void advance_check(ID3D12CommandQueue* queue) {
    const std::lock_guard lock(g_mutex);
    if (!g_check.data) return;
    const UINT64 done = g_check.fence->GetCompletedValue();
    for (UINT t = 0; t < kBuffers; ++t) {
        Check::Turn& turn = g_check.turns[t];
        if (turn.value == 0 || turn.value > done) continue;
        const UINT64* scene = g_check.data + UINT64{2} * t * kQuestions;
        const UINT64* prepass = scene + kQuestions;
        for (size_t i = 0; i < turn.answers.size(); ++i) {
            ++g_counts.checked;
            if (prepass[turn.answers[i]] != 0) continue;
            ++g_counts.hidden;
            if (scene[i] != 0) ++g_counts.wrong;
        }
        turn.answers.clear();
        turn.value = 0;
    }
    Check::Turn& turn = g_check.turns[g_check.turn];
    if (!queue || turn.value != 0 || turn.answers.empty()) return;
    const list_state::Ours ours;
    const UINT64 at = UINT64{2} * g_check.turn * kQuestions * sizeof(UINT64);
    if (FAILED(turn.allocator->Reset()) || FAILED(g_check.list->Reset(turn.allocator.Get(), nullptr))) {
        turn.answers.clear();
        return;
    }
    g_check.list->ResolveQueryData(g_check.heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, g_check.turn * kQuestions,
                                   static_cast<UINT>(turn.answers.size()), g_check.readback.Get(), at);
    g_check.list->CopyBufferRegion(g_check.readback.Get(), at + kQuestions * sizeof(UINT64),
                                   g_answers[turn.buffer].Get(), 0, kQuestions * sizeof(UINT64));
    if (FAILED(g_check.list->Close())) {
        turn.answers.clear();
        return;
    }
    ID3D12CommandList* lists[] = {g_check.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(g_check.fence.Get(), ++g_check.value);
    turn.value = g_check.value;
    g_check.turn = (g_check.turn + 1) % kBuffers;
}

int read_command() {  // 2 : check, 1 : on, 0 : off, -1 : rien
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\hiddenskip.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return -1;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return -1;  // déjà prise : la surveillance répond avec un peu de retard
    return word == "check" ? 2 : word == "on" ? 1 : word == "off" ? 0 : -1;
}

}  // namespace

void on_device(ID3D12Device* device) { g_device = device; }

void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t pixel_print) {
    const D3D12_DEPTH_STENCIL_DESC& depth = desc.DepthStencilState;
    Pipeline out;
    const bool plain = depth.DepthEnable && !depth.StencilEnable && !desc.GS.pShaderBytecode &&
                       !desc.HS.pShaderBytecode && !desc.DS.pShaderBytecode && desc.StreamOutput.NumEntries == 0;
    const bool writes = depth.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL;
    if (plain && writes && depth.DepthFunc == D3D12_COMPARISON_FUNC_LESS_EQUAL && pixel_print == kPrepassPixel) {
        out.pass = Pass::Prepass;
    } else if (plain && !writes && depth.DepthFunc == D3D12_COMPARISON_FUNC_EQUAL) {
        out.pass = Pass::Scene;
    }
    const std::lock_guard lock(g_mutex);
    if (out.pass == Pass::None) {
        g_pipelines.erase(pipeline);  // une adresse peut resservir
    } else {
        out.raster = raster_of(desc);
        g_pipelines[pipeline] = out;
    }
}

bool active() { return g_active.load(std::memory_order_relaxed); }

void on_list_reset(const void* list) { t_lists.erase(list); }

void on_targets(const void* list, Pass pass, const void* depth) {
    List& now = list_of(list);
    now.pass = pass;
    now.depth = depth;
    if (pass == Pass::None) return;
    const std::lock_guard lock(g_mutex);
    if (pass == Pass::Scene) {
        g_frame.scene = true;
    } else if (g_frame.scene || g_frame.depth != depth) {
        next_frame_locked();
        g_frame.depth = depth;
    }
}

void on_depth_clear(const void* depth) {
    const std::lock_guard lock(g_mutex);
    if (depth == g_frame.depth) next_frame_locked();  // les réponses ne valent plus
}

void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view) {
    if (!list_state::ours_active()) list_of(list).indices = view ? *view : D3D12_INDEX_BUFFER_VIEW{};
}

void on_predication(const void* list, const ID3D12Resource* buffer) {
    if (!list_state::ours_active()) list_of(list).theirs = buffer != nullptr;
}

void before_draw(ID3D12GraphicsCommandList* list, const void* pipeline, UINT count, UINT instances, UINT first,
                 INT base) {
    t_query = kNone;
    t_conditional = false;
    t_check = kNone;
    if (!active() || count < kLeast || instances != 1 || list_state::ours_active()) return;
    const List& now = list_of(list);
    if (now.pass == Pass::None || now.theirs || !now.indices.BufferLocation) return;
    Key key{now.indices.BufferLocation + UINT64{first} * (now.indices.Format == DXGI_FORMAT_R32_UINT ? 4 : 2), count,
            base, {}};
    const D3D12_GPU_VIRTUAL_ADDRESS world = list_state::current_cbv(list, list_state::kGraphics, kWorldRoot);
    if (!world || !capture::constants::read(world, key.world.data(), sizeof(key.world))) return;

    const std::lock_guard lock(g_mutex);
    const auto known = g_pipelines.find(pipeline);
    if (known == g_pipelines.end() || known->second.pass != now.pass || now.depth != g_frame.depth) return;
    if (now.pass == Pass::Prepass) {
        const DWORD thread = GetCurrentThreadId();
        if (g_frame.thread == 0) g_frame.thread = thread;
        // Un jumeau rend la réponse douteuse même quand il n'a pas droit à la sienne.
        if (const auto twin = g_frame.answers.find(key); twin != g_frame.answers.end()) {
            twin->second.query = kNone;
            ++g_counts.twins;
            return;
        }
        if (g_frame.resolved || g_frame.thread != thread || g_frame.used >= kQuestions) {
            g_frame.answers[key] = {kNone, 0};
            return;
        }
        t_query = g_frame.used++;
        g_frame.answers[key] = {t_query, known->second.raster};
        ++g_counts.asked;
        list->BeginQuery(g_heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, t_query);
        return;
    }
    const auto answer = g_frame.answers.find(key);
    // Même fil que la pré-passe : enregistrée après elle, donc envoyée après elle.
    if (answer == g_frame.answers.end() || answer->second.query == kNone ||
        answer->second.raster != known->second.raster || g_frame.thread != GetCurrentThreadId()) {
        ++g_counts.unknown;
        return;
    }
    ID3D12Resource* const answers = g_answers[g_frame.buffer].Get();
    if (!g_frame.resolved) {
        g_frame.resolved = true;
        const list_state::Ours ours;
        list->ResolveQueryData(g_heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, 0, g_frame.used, answers, 0);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {answers, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PREDICATION};
        list->ResourceBarrier(1, &barrier);
    }
    if (g_checking.load(std::memory_order_relaxed)) {
        Check::Turn& turn = g_check.turns[g_check.turn];
        // Encore à la carte, ou reste d'une autre image : pas de vérification pour ce dessin.
        if (turn.value != 0 || turn.answers.size() >= kQuestions ||
            (!turn.answers.empty() && turn.buffer != g_frame.buffer)) {
            return;
        }
        turn.buffer = g_frame.buffer;
        t_check = g_check.turn * kQuestions + static_cast<UINT>(turn.answers.size());
        turn.answers.push_back(answer->second.query);
        list->BeginQuery(g_check.heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, t_check);
        return;
    }
    const list_state::Ours ours;
    list->SetPredication(answers, UINT64{answer->second.query} * sizeof(UINT64), D3D12_PREDICATION_OP_EQUAL_ZERO);
    t_conditional = true;
    ++g_counts.conditional;
}

void after_draw(ID3D12GraphicsCommandList* list) {
    if (t_query != kNone) {
        list->EndQuery(g_heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, t_query);
        t_query = kNone;
    }
    if (t_check != kNone) {
        list->EndQuery(g_check.heap.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, t_check);
        t_check = kNone;
    }
    if (t_conditional) {
        const list_state::Ours ours;
        list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        t_conditional = false;
    }
}

void on_present(const bool* measured, ID3D12CommandQueue* queue) {
    static bool wanted = false, failed = false, checking = false;
    advance_check(queue);
    if (const int asked = read_command(); asked >= 0) {
        wanted = asked != 0;
        checking = asked == 2;
        diag::log("saut des objets cachés : demande « %s »", checking ? "check" : wanted ? "on" : "off");
    }
    const bool on = (measured ? *measured : wanted) && !failed;
    const bool check = on && checking && !measured;
    if (on == active() && check == g_checking) return;
    if (on && (!create() || (check && !create_check()))) {
        failed = true;
        diag::log("saut des objets cachés : création refusée, inactif");
        return;
    }
    {
        const std::lock_guard lock(g_mutex);
        next_frame_locked();
        g_frame.depth = nullptr;  // rien avant la prochaine pré-passe entière
        g_checking = check;
    }
    if (on) ++g_period;
    g_active = on;
}

Counts take() {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_counts, {});
}

}  // namespace hidden_skip
