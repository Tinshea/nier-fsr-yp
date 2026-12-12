#include "capture/hidden_census.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "capture/constants.h"
#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/list_state.h"

namespace capture::hidden_census {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kQueries = 8192;    // dessins par image relevée
constexpr UINT kWorldRoot = 11;    // cb11 des vertex shaders : matrices de l'objet
constexpr unsigned kWait = 8;      // images avant de lire : les listes de l'image relevée sont alors envoyées
constexpr unsigned kRetry = 240;   // images sans relevé complet (chargement, menu) : il est recommencé
constexpr unsigned kRetries = 100;  // puis tout est abandonné
constexpr unsigned kNone = ~0u;

struct Pipeline {
    uint64_t vertex = 0, pixel = 0;
    int compare = 0;  // D3D12_COMPARISON_FUNC, 0 : pas de test de profondeur
    bool writes = false, blends = false;
};
struct Draw {
    Pass pass = Pass::None;
    Pipeline pipeline;
    UINT count = 0, instances = 0;
    uint64_t mesh = 0;    // ce qui est dessiné : mêmes indices, même base
    uint64_t object = 0;  // où : matrice de l'objet, 0 si illisible
};

// Le relevé commence à la pré-passe qui suit une scène, et finit à la pré-passe suivante : une image entière, même si
// le fil qui enregistre les dessins est en retard sur l'affichage.
enum class State { Idle, WaitScene, WaitPrepass, Recording, RecordingScene, Done };
std::atomic<State> g_state{State::Idle};

std::mutex g_mutex;  // protège les pipelines et les dessins
std::unordered_map<const void*, Pipeline> g_pipelines;
std::vector<Draw> g_draws;
unsigned g_left_out = 0;

ComPtr<ID3D12Device> g_device;
ComPtr<ID3D12QueryHeap> g_visible, g_work;
ComPtr<ID3D12Resource> g_readback;
const unsigned char* g_data = nullptr;
ComPtr<ID3D12CommandAllocator> g_allocator;
ComPtr<ID3D12GraphicsCommandList> g_list;
ComPtr<ID3D12Fence> g_fence;
UINT64 g_value = 0;

struct List {
    Pass pass = Pass::None;
    D3D12_INDEX_BUFFER_VIEW indices{};
};
thread_local std::unordered_map<const void*, List> t_lists;
thread_local unsigned t_query = kNone;

// Fil d'affichage seulement.
std::wstring g_path;
unsigned g_wanted = 0, g_taken = 0, g_since = 0, g_retries = 0;
SYSTEMTIME g_time{};  // fin de l'image relevée
double g_interval = 0;
ULONGLONG g_next = 0;
bool g_sent = false;

constexpr UINT64 kWorkOffset = kQueries * sizeof(UINT64);
constexpr UINT64 kBytes = kWorkOffset + kQueries * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);

std::wstring folder() { return diag::directory() + L"nier_fsr_bench\\"; }

uint64_t mix(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}
constexpr uint64_t kSeed = 14695981039346656037ull;

bool prepare() {
    if (g_data) return true;
    if (!g_device) return false;
    const list_state::Ours ours;
    D3D12_QUERY_HEAP_DESC queries{};
    queries.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
    queries.Count = kQueries;
    D3D12_QUERY_HEAP_DESC work = queries;
    work.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kBytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* data = nullptr;
    if (FAILED(g_device->CreateQueryHeap(&queries, IID_PPV_ARGS(&g_visible))) ||
        FAILED(g_device->CreateQueryHeap(&work, IID_PPV_ARGS(&g_work))) ||
        FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&g_readback))) ||
        FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_allocator))) ||
        FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocator.Get(), nullptr,
                                           IID_PPV_ARGS(&g_list))) ||
        FAILED(g_list->Close()) || FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))) ||
        FAILED(g_readback->Map(0, nullptr, &data))) {
        return false;
    }
    g_data = static_cast<const unsigned char*>(data);
    return true;
}

void arm() {
    {
        const std::lock_guard lock(g_mutex);
        g_draws.clear();
        g_left_out = 0;
    }
    g_since = 0;
    g_sent = false;
    g_state = State::WaitScene;
}

void stop(const char* why) {
    g_state = State::Idle;
    g_wanted = 0;
    diag::log("objets cachés : %s (%u relevés)", why, g_taken);
}

bool read_request() {
    static unsigned frames = 0;
    static const std::wstring path = folder() + L"hidden.txt";
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return false;
    std::string asked;
    unsigned count = 1;
    double interval = 0;
    {
        std::ifstream file(path);
        if (file >> asked && file >> count) file >> interval;
    }
    if (!DeleteFileW(path.c_str())) return false;  // déjà prise : la surveillance répond avec un peu de retard
    std::wstring name;
    for (const char c : asked) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            name += static_cast<wchar_t>(c);
        }
    }
    g_path = folder() + L"hidden_" + (name.empty() ? L"sans_nom" : name) + L".txt";
    g_wanted = (std::min)((std::max)(count, 1u), 1000u);
    g_interval = interval > 0 ? interval : 0;
    g_taken = g_retries = 0;
    return true;
}

// Demande à la carte de recopier les réponses.
bool send(ID3D12CommandQueue* queue, UINT used) {
    const list_state::Ours ours;
    if (FAILED(g_allocator->Reset()) || FAILED(g_list->Reset(g_allocator.Get(), nullptr))) return false;
    g_list->ResolveQueryData(g_visible.Get(), D3D12_QUERY_TYPE_OCCLUSION, 0, used, g_readback.Get(), 0);
    g_list->ResolveQueryData(g_work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, used, g_readback.Get(),
                             kWorkOffset);
    if (FAILED(g_list->Close())) return false;
    ID3D12CommandList* lists[] = {g_list.Get()};
    queue->ExecuteCommandLists(1, lists);
    return SUCCEEDED(queue->Signal(g_fence.Get(), ++g_value));
}

void write_frame() {
    std::vector<Draw> draws;
    unsigned left_out = 0;
    {
        const std::lock_guard lock(g_mutex);
        draws.swap(g_draws);
        left_out = g_left_out;
    }
    std::vector<unsigned char> data(g_data, g_data + kBytes);
    // Le fil d'affichage ne touche pas au disque. Un relevé à la fois : le précédent est écrit depuis longtemps.
    std::thread([draws = std::move(draws), data = std::move(data), left_out, index = g_taken, time = g_time, path = g_path] {
        static std::mutex writing;
        const std::lock_guard lock(writing);
        std::FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"ab") != 0 || !file) {
            diag::log("objets cachés : fichier impossible à écrire");
            return;
        }
        std::fprintf(file, "frame %u left_out %u time %02u:%02u:%02u\n", index, left_out, time.wHour, time.wMinute,
                     time.wSecond);
        const auto* visible = reinterpret_cast<const UINT64*>(data.data());
        const auto* work = reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(data.data() + kWorkOffset);
        for (size_t i = 0; i < draws.size(); ++i) {
            const Draw& d = draws[i];
            std::fprintf(file, "%c %016llx %016llx %d %d %d %u %u %016llx %016llx %llu %llu %llu %llu\n",
                         d.pass == Pass::Prepass ? 'p' : 's', static_cast<unsigned long long>(d.pipeline.vertex),
                         static_cast<unsigned long long>(d.pipeline.pixel), d.pipeline.compare, d.pipeline.writes,
                         d.pipeline.blends, d.count, d.instances, static_cast<unsigned long long>(d.mesh),
                         static_cast<unsigned long long>(d.object), static_cast<unsigned long long>(visible[i]),
                         static_cast<unsigned long long>(work[i].VSInvocations),
                         static_cast<unsigned long long>(work[i].CPrimitives),
                         static_cast<unsigned long long>(work[i].PSInvocations));
        }
        std::fprintf(file, "end\n");
        std::fclose(file);
    }).detach();
}

}  // namespace

void on_device(ID3D12Device* device) { g_device = device; }

void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print,
                 uint64_t pixel_print) {
    Pipeline out;
    out.vertex = vertex_print;
    out.pixel = pixel_print;
    out.compare = desc.DepthStencilState.DepthEnable ? static_cast<int>(desc.DepthStencilState.DepthFunc) : 0;
    out.writes = desc.DepthStencilState.DepthEnable &&
                 desc.DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL;
    out.blends = desc.BlendState.RenderTarget[0].BlendEnable != FALSE;
    const std::lock_guard lock(g_mutex);
    g_pipelines[pipeline] = out;
}

bool busy() { return g_state.load(std::memory_order_relaxed) != State::Idle; }

void on_list_reset(const void* list) { t_lists.erase(list); }

void on_targets(const void* list, Pass pass) {
    t_lists[list].pass = pass;
    if (pass == Pass::None) return;
    const std::lock_guard lock(g_mutex);
    const State state = g_state.load();
    if (pass == Pass::Scene) {
        if (state == State::WaitScene) g_state = State::WaitPrepass;
        if (state == State::Recording) g_state = State::RecordingScene;
    } else {
        if (state == State::WaitPrepass) g_state = State::Recording;
        if (state == State::RecordingScene) g_state = State::Done;
    }
}

void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view) {
    if (!list_state::ours_active()) t_lists[list].indices = view ? *view : D3D12_INDEX_BUFFER_VIEW{};
}

void before_draw(ID3D12GraphicsCommandList* list, const void* pipeline, bool indexed, UINT count, UINT instances,
                 UINT first, INT base) {
    t_query = kNone;
    const State state = g_state.load(std::memory_order_relaxed);
    if ((state != State::Recording && state != State::RecordingScene) || list_state::ours_active()) return;
    const auto found = t_lists.find(list);
    if (found == t_lists.end() || found->second.pass == Pass::None) return;
    Draw draw;
    draw.pass = found->second.pass;
    draw.count = count;
    draw.instances = instances;
    const D3D12_INDEX_BUFFER_VIEW& view = found->second.indices;
    const UINT64 start = indexed ? view.BufferLocation + UINT64{first} * (view.Format == DXGI_FORMAT_R32_UINT ? 4 : 2) : 0;
    draw.mesh = mix(mix(kSeed, &start, sizeof(start)), &base, sizeof(base));
    float world[12];
    const D3D12_GPU_VIRTUAL_ADDRESS address = list_state::current_cbv(list, list_state::kGraphics, kWorldRoot);
    if (address && constants::read(address, world, sizeof(world))) draw.object = mix(kSeed, world, sizeof(world));
    {
        const std::lock_guard lock(g_mutex);
        if (g_draws.size() >= kQueries) {
            ++g_left_out;
            return;
        }
        const auto known = g_pipelines.find(pipeline);
        if (known != g_pipelines.end()) draw.pipeline = known->second;
        t_query = static_cast<unsigned>(g_draws.size());
        g_draws.push_back(draw);
    }
    list->BeginQuery(g_visible.Get(), D3D12_QUERY_TYPE_OCCLUSION, t_query);
    list->BeginQuery(g_work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, t_query);
}

void after_draw(ID3D12GraphicsCommandList* list) {
    if (t_query == kNone) return;
    list->EndQuery(g_work.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, t_query);
    list->EndQuery(g_visible.Get(), D3D12_QUERY_TYPE_OCCLUSION, t_query);
    t_query = kNone;
}

void on_present(ID3D12CommandQueue* queue) {
    if (!queue) return;
    const State state = g_state.load();
    if (state == State::Idle) {
        if (g_wanted == 0) {
            if (!read_request()) return;
            if (!prepare()) {
                stop("compteurs impossibles à créer");
                return;
            }
            diag::log("objets cachés : %u relevés demandés", g_wanted);
            arm();
        } else if (GetTickCount64() >= g_next) {
            arm();
        }
        return;
    }
    ++g_since;
    if (state != State::Done) {
        if (g_since <= kRetry) return;
        if (++g_retries > kRetries) {
            stop("aucune image complète, abandon");
        } else {
            arm();
        }
        return;
    }
    static unsigned settled = 0;
    if (!g_sent) {
        if (++settled < kWait) return;
        settled = 0;
        UINT used = 0;
        {
            const std::lock_guard lock(g_mutex);
            used = static_cast<UINT>(g_draws.size());
        }
        if (used == 0 || !send(queue, used)) {
            stop("image vide ou lecture refusée, abandon");
            return;
        }
        g_sent = true;
        GetLocalTime(&g_time);
        return;
    }
    if (g_fence->GetCompletedValue() < g_value) return;
    write_frame();
    ++g_taken;
    g_retries = 0;
    g_next = GetTickCount64() + static_cast<ULONGLONG>(g_interval * 1000);
    g_state = State::Idle;
    if (g_taken >= g_wanted) stop("fini");
}

}  // namespace capture::hidden_census
