#include "fsr/shadow_trim.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "capture/constants.h"
#include "capture/mesh_bounds.h"
#include "capture/vertex_input.h"
#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/lean_store.h"
#include "fsr/list_state.h"
#include "fsr/mesh_weld.h"
#include "fsr/pipeline_memo.h"

namespace shadow_trim {
namespace {

using Microsoft::WRL::ComPtr;
using Address = D3D12_GPU_VIRTUAL_ADDRESS;
using capture::mesh_bounds::Box;
using capture::vertex_input::Element;
using capture::vertex_input::kSlots;

// Vertex shaders du décor fixe : position = cb5 (monde -> cascade) x cb11 (objet) x sommet, rien d'autre.
constexpr uint64_t kShaders[] = {0x86c1ddecf74acb7e, 0x34f08d2d870d4606};
// Et de l'image : position = cb0[4..7] (projection) x cb0[0..3] (vue) x cb11 (objet) x sommet, rien d'autre
// (tools/re/position_check.py). Les deux premiers sont ceux de la pré-passe.
constexpr uint64_t kViewShaders[] = {0xa395e0e4bbd7e477, 0x32374c8e8fe4b83c, 0xc05732486f769013,
                                     0x05d2f2ad2d009380, 0x7f0385d58edcf0df, 0x928c33ba001de920,
                                     0x238a5d88d890e403, 0x147f9bc35ade258a, 0xc1963e1ba0adcb59};
// Modèles allégés : vertex shaders dont la position est la seule entrée, et pixel shaders qui n'en lisent que la
// position (0 : pas de pixel shader). Le feuillage découpé (34f08d2d, 32374c8e) lit aussi la texture : jamais allégé.
constexpr uint64_t kLeanShaders[] = {0x86c1ddecf74acb7e, 0xa395e0e4bbd7e477};
constexpr uint64_t kLeanPixels[] = {0, 0x22da10b4f9af267c, 0x9197666cbe537b48};
constexpr UINT kWorldRoot = 11, kLightRoot = 5, kViewRoot = 0;
// Chaque dessin testé coûte du temps de processeur. Les dessins plus petits et la cascade la plus lointaine (où
// presque tout est dans le carré) font la moitié des tests pour un dixième du gain : pas testés (notes/bench/b4.md).
constexpr UINT kLeast = 3000;  // indices
constexpr float kMargin = 0.05f;          // en demi-largeurs de cascade, ou d'image
constexpr unsigned kWait = 3;             // images entre le premier dessin d'un objet et sa recopie : il est alors rempli
constexpr unsigned kRecheckEvery = 10;    // images entre deux remesures
constexpr unsigned kRecheckAfter = 1800;  // images avant de remesurer un objet
constexpr size_t kMaxMeshes = 20000;
// Modèles allégés, quand leur mémoire est pleine (b4_s69 : 1500 refusés en traversant les ruines, pour 500 dessinés par
// image) : la place de ceux qui ne servent plus est reprise, et les autres sont réessayés.
constexpr unsigned kLeanIdle = 600;    // images sans servir avant de perdre sa place
constexpr unsigned kEvictEvery = 120;  // images entre deux reprises
constexpr unsigned kLeanRetry = 300;   // images avant de réessayer un modèle qui n'a pas trouvé de place
constexpr UINT64 kReadback = 32ull << 20;
constexpr UINT64 kPerJob = 4ull << 20;  // visé par recopie, sauf un objet plus gros à lui seul
constexpr UINT64 kUpload = 16ull << 20;  // modèles allégés envoyés à la carte en une fois
constexpr UINT kQueries = 8192;
constexpr unsigned kCheckFrames = 100;

bool g_ready = false;
ComPtr<ID3D12Device> g_device;
std::atomic<bool> g_active{false};    // saute les dessins des ombres
std::atomic<bool> g_view{false};      // saute ceux de l'image
std::atomic<bool> g_lean{false};      // dessine les modèles allégés
std::atomic<bool> g_lean_learning{false};  // les prépare
std::atomic<bool> g_lean_failed{false};
std::atomic<bool> g_lean_room{true};      // il reste de la place
std::atomic<bool> g_lean_starved{false};  // un modèle en a manqué
std::atomic<bool> g_learning{false};  // suit les objets de l'image, pour les sauter ou s'y préparer
std::atomic<bool> g_checking{false};  // les compte sans les sauter
std::atomic<bool> g_broken{false};
std::atomic<unsigned> g_frame{0};
std::atomic<unsigned> g_next_recheck{0};

struct Key {
    Address indices = 0, vertices = 0;
    UINT count = 0, stride = 0, offset = 0;
    INT base = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;  // position
    bool wide = false;                         // indices de 32 bits
    bool operator==(const Key& o) const {
        return indices == o.indices && vertices == o.vertices && count == o.count && stride == o.stride &&
               offset == o.offset && base == o.base && format == o.format && wide == o.wide;
    }
    UINT64 index_bytes() const { return static_cast<UINT64>(count) * (wide ? 4 : 2); }
};
struct Hash {
    size_t operator()(const Key& k) const {
        uint64_t h = k.indices * 0x9E3779B97F4A7C15ull;
        h = (h ^ (h >> 29) ^ k.vertices) * 0xBF58476D1CE4E5B9ull;
        h = (h ^ (h >> 32) ^ (static_cast<uint64_t>(k.count) << 32 | static_cast<uint32_t>(k.base))) *
            0x94D049BB133111EBull;
        return static_cast<size_t>(h ^ (h >> 31));
    }
};

struct Lean {
    // Coming : prêt, pas encore dans la carte ; Full : réponse de prepare() seulement, jamais gardé.
    enum class State { None, Coming, Ready, Refused, Full } state = State::None;
    UINT count = 0;
    lean_store::Place place;  // positions, puis indices
    D3D12_VERTEX_BUFFER_VIEW vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
};

struct Mesh {
    enum class State { Waiting, Known, Refused } state = State::Waiting;
    Box box;
    uint64_t content = 0;  // empreinte des indices et des positions
    Lean lean;
    unsigned lean_retry = 0;  // image où le réessayer, s'il a manqué de place
    std::atomic<unsigned> lean_used{0};  // dernière image qui l'aurait dessiné ; écrit sous le verrou partagé
    uint64_t id = 0;        // change quand l'objet est oublié puis revu
    unsigned asked = 0;     // image de la demande de mesure
    unsigned measured = 0;  // image de la dernière mesure
    bool queued = false;
    UINT vertex_bytes = 0;
    // Tenus seulement jusqu'à la recopie.
    ComPtr<ID3D12Resource> vertex_buffer, index_buffer;
    UINT64 vertex_at = 0, index_at = 0;
};

std::shared_mutex g_mutex;  // protège ce qui suit
capture::vertex_input::Buffers g_buffers;
struct Pipeline {
    Element position;
    bool view = false;  // shader de l'image, sinon des ombres
    bool lean = false;  // ne lit que la position : modèle allégé possible
    uint64_t print = 0;
};
std::unordered_map<const void*, Pipeline> g_pipelines;  // shaders retenus
std::atomic<unsigned> g_pipelines_version{1};           // change après chaque modification de g_pipelines
std::unordered_map<Key, Mesh, Hash> g_meshes;
std::unordered_map<Address, std::vector<Key>> g_users;  // début d'un tampon -> objets qui s'en servent
std::vector<Key> g_waiting;
uint64_t g_next_id = 1;
unsigned g_forgotten = 0, g_rechecked = 0, g_evicted = 0, g_last_evict = 0;
lean_store::Store g_store;
Check g_last_checks[2];  // ombres, image

std::atomic<uint64_t> g_lean_draws{0}, g_lean_before{0}, g_lean_after{0};  // indices du jeu, et ceux dessinés

struct Tally {
    std::atomic<uint64_t> tested{0}, skipped{0}, indices{0};
    Counts::Sort take() { return {tested.exchange(0), skipped.exchange(0), indices.exchange(0)}; }
};
Tally g_tallies[2];  // ombres, image

struct List {
    float size = 0;  // côté de la texture des cascades, 0 : autre cible
    bool tested = false;  // une des trois premières cascades
    D3D12_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    std::array<D3D12_VERTEX_BUFFER_VIEW, kSlots> vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
    Address light_address = 0;  // matrice de cascade déjà lue sur cette liste
    float light[16] = {};
    Address view_address = 0;  // de même pour la caméra : projection x vue
    float view[16] = {};
};
thread_local std::unordered_map<const void*, List> t_lists;
thread_local const void* t_last_list = nullptr;  // la dernière servie est gardée sous la main
thread_local List* t_last = nullptr;
thread_local UINT t_query = kQueries;  // question ouverte autour du dessin en cours

// Recopie en cours : au fil d'affichage, puis au fil de calcul tant que g_busy.
struct Want {
    Key key;
    uint64_t id;
    UINT64 vertices, indices;  // places dans la recopie
    UINT vertex_bytes;
    bool lean;  // préparer aussi le modèle allégé
};
// Modèle allégé écrit dans le tampon d'envoi par le fil de calcul, à recopier dans la carte au Present suivant.
struct Built {
    Key key;
    uint64_t id;
    Lean lean;
    UINT64 from, size;
};
struct Job {
    ComPtr<ID3D12Resource> readback;
    const unsigned char* data = nullptr;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    std::vector<Want> wants;
    std::vector<ComPtr<ID3D12Resource>> held;
    bool pending = false, failed = false;
    ComPtr<ID3D12Resource> upload;  // créé au premier modèle allégé
    unsigned char* upload_data = nullptr;
    std::vector<Built> built;
};
Job g_job;
std::atomic<bool> g_busy{false};

// Vérification : une question à la carte par dessin testé.
struct Questions {
    enum class Phase { Off, Asking, Settling, Resolving };
    ComPtr<ID3D12QueryHeap> heap;
    ComPtr<ID3D12Resource> readback;
    const UINT64* data = nullptr;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    struct Asked {
        bool outside = false, view = false;
        // Pour expliquer une erreur, seulement si « outside » : ce qui a servi au calcul, et où c'était lu.
        uint64_t print = 0;
        Key key;
        Box box;
        unsigned age = 0;  // images depuis la mesure de la boîte
        Address world_address = 0, camera_address = 0;
        float world[16] = {}, camera[16] = {};
        bool world_moved = false, camera_moved = false;  // relus au Present suivant : changés
        bool outside_later = false;                      // le verdict avec les valeurs relues
    };
    std::vector<Asked> asked = std::vector<Asked>(kQueries);
    std::atomic<UINT> used{0};
    unsigned explained = 0;  // erreurs détaillées dans le journal pour cette vérification
    Phase phase = Phase::Off;
    unsigned since = 0, left = 0;
    Check checks[2];  // ombres, image
};
Questions g_questions;
bool g_on = true, g_view_on = false;  // modes demandés par shadowtrim.txt
enum class Order { None, On, Off } g_lean_order = Order::None;  // de même ; None : le réglage du menu décide

List& list_of(const void* list) {
    if (list != t_last_list) {
        t_last = &t_lists[list];
        t_last_list = list;
    }
    return *t_last;
}

// Ce qu'on sait de ce pipeline, sans verrou tant que g_pipelines ne change pas. Slot kSlots : pas retenu.
const Pipeline& pipeline_of(const void* pipeline) {
    struct Tag;
    const unsigned version = g_pipelines_version.load(std::memory_order_acquire);
    return thread_memo<Pipeline, Tag>().get(pipeline, version, [](const void* key) {
        const std::shared_lock lock(g_mutex);
        const auto found = g_pipelines.find(key);
        if (found != g_pipelines.end()) return found->second;
        Pipeline none;
        none.position.slot = kSlots;
        return none;
    });
}

// Les fonctions « _locked » : g_mutex est tenu en écriture.
void forget_users_locked(Address buffer, Address begin, Address end) {
    const auto users = g_users.find(buffer);
    if (users == g_users.end()) return;
    std::vector<Key> kept;
    for (const Key& key : users->second) {
        const auto mesh = g_meshes.find(key);
        if (mesh == g_meshes.end()) continue;
        const bool touched = (key.indices < end && key.indices + key.index_bytes() > begin) ||
                             (key.vertices < end && key.vertices + mesh->second.vertex_bytes > begin);
        if (touched) {
            g_store.retire(mesh->second.lean.place, g_frame.load(std::memory_order_relaxed));
            g_meshes.erase(mesh);
            ++g_forgotten;
        } else {
            kept.push_back(key);
        }
    }
    if (kept.empty()) {
        g_users.erase(users);
    } else {
        users->second = std::move(kept);
    }
}

void forget_all_locked() {
    g_forgotten += static_cast<unsigned>(g_meshes.size());
    for (const auto& [key, mesh] : g_meshes) {
        g_store.retire(mesh.lean.place, g_frame.load(std::memory_order_relaxed));
    }
    g_meshes.clear();
    g_users.clear();
    g_waiting.clear();
}

// Demande la mesure de l'objet que le jeu vient de brancher.
void ask_locked(const Key& key, UINT vertex_bytes) {
    if (g_meshes.size() >= kMaxMeshes) forget_all_locked();
    const auto [found, added] = g_meshes.try_emplace(key);
    Mesh& mesh = found->second;
    if (!added && (mesh.queued || mesh.state != Mesh::State::Known)) return;  // déjà demandé par un autre fil
    const auto* vertices = g_buffers.find(key.vertices, vertex_bytes);
    const auto* indices = g_buffers.find(key.indices, key.index_bytes());
    const bool usable = vertices && indices && vertices->gpu_only && indices->gpu_only && vertex_bytes &&
                        vertex_bytes + key.index_bytes() + 64 <= kReadback;
    if (added) {
        mesh.id = g_next_id++;
        if (vertices) g_users[vertices->begin].push_back(key);
        if (indices && indices != vertices) g_users[indices->begin].push_back(key);
        if (!usable) mesh.state = Mesh::State::Refused;
    }
    mesh.vertex_bytes = vertex_bytes;
    if (!usable) return;
    mesh.vertex_buffer = vertices->resource;
    mesh.index_buffer = indices->resource;
    mesh.vertex_at = key.vertices - vertices->begin;
    mesh.index_at = key.indices - indices->begin;
    mesh.asked = g_frame.load(std::memory_order_relaxed);
    mesh.queued = true;
    g_waiting.push_back(key);
}

bool make_list(ComPtr<ID3D12CommandAllocator>& allocator, ComPtr<ID3D12GraphicsCommandList>& list,
               ComPtr<ID3D12Fence>& fence) {
    return SUCCEEDED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
           SUCCEEDED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                                 IID_PPV_ARGS(&list))) &&
           SUCCEEDED(list->Close()) &&
           SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
}

// Tampon de relecture, gardé ouvert.
const void* make_readback(UINT64 size, ComPtr<ID3D12Resource>& out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* data = nullptr;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&out))) ||
        FAILED(out->Map(0, nullptr, &data))) {
        return nullptr;
    }
    return data;
}

bool send(ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* list, ID3D12Fence* fence, UINT64 value) {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list};
    queue->ExecuteCommandLists(1, lists);
    return SUCCEEDED(queue->Signal(fence, value));
}

uint64_t content_of(const capture::mesh_bounds::Mesh& mesh) {
    uint64_t h = mesh.count;
    const auto add = [&h](uint64_t value) { h = (h ^ (h >> 29) ^ value) * 0x9E3779B97F4A7C15ull; };
    const size_t width = mesh.wide ? 4 : 2;
    const size_t bytes = mesh.position.format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 6 : 12;
    for (uint32_t i = 0; i < mesh.count; ++i) {
        uint32_t index = 0, p[3] = {};
        std::memcpy(&index, mesh.indices + i * width, width);
        const unsigned char* from =
            capture::mesh_bounds::element(mesh.position, static_cast<int64_t>(index) + mesh.base, bytes);
        if (from) std::memcpy(p, from, bytes);
        add(static_cast<uint64_t>(index) << 32 | p[0]);
        add(static_cast<uint64_t>(p[1]) << 32 | p[2]);
    }
    return h;
}

// Tampon d'envoi des modèles allégés, gardé ouvert. Fil de calcul.
bool make_upload() {
    if (g_job.upload_data) return true;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kUpload;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* data = nullptr;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                 nullptr, IID_PPV_ARGS(&g_job.upload))) ||
        FAILED(g_job.upload->Map(0, nullptr, &data))) {
        return false;
    }
    g_job.upload_data = static_cast<unsigned char*>(data);
    return true;
}

// Prépare le modèle allégé d'un objet et l'écrit à `at` dans le tampon d'envoi. Fil de calcul, sans verrou.
// None : plus de place dans l'envoi cette fois, à redemander. Full : plus de place dans la carte.
Lean::State prepare(const Want& want, const capture::mesh_bounds::Mesh& mesh, UINT64& at) {
    mesh_weld::Result lean;
    if (!mesh_weld::build(mesh, lean)) return Lean::State::Refused;
    const bool wide = lean.positions.size() > 0xFFFF;
    const UINT64 vertex_size = lean.positions.size() * 12, index_size = lean.indices.size() * (wide ? 4 : 2);
    const UINT64 size = vertex_size + index_size;
    if (size > kUpload || size > g_store.block_size) return Lean::State::Refused;
    if (at + size > kUpload) return Lean::State::None;
    lean_store::Place place;
    bool full = false;
    {
        const std::unique_lock lock(g_mutex);
        place = g_store.take(size);
        full = g_store.full();
    }
    if (place.block < 0) {
        if (full) return Lean::State::Full;
        auto block = lean_store::Store::make_block(g_device.Get(), g_store.block_size);
        if (!block) return Lean::State::Refused;
        const std::unique_lock lock(g_mutex);
        g_store.add_block(std::move(block));
        place = g_store.take(size);
    }
    unsigned char* to = g_job.upload_data + at;
    std::memcpy(to, lean.positions.data(), static_cast<size_t>(vertex_size));
    if (wide) {
        std::memcpy(to + vertex_size, lean.indices.data(), static_cast<size_t>(index_size));
    } else {
        std::vector<uint16_t> narrow(lean.indices.size());
        std::transform(lean.indices.begin(), lean.indices.end(), narrow.begin(),
                       [](uint32_t v) { return static_cast<uint16_t>(v); });
        std::memcpy(to + vertex_size, narrow.data(), static_cast<size_t>(index_size));
    }
    Built built{want.key, want.id, {}, at, size};
    built.lean.state = Lean::State::Ready;
    built.lean.count = static_cast<UINT>(lean.indices.size());
    built.lean.place = place;
    built.lean.vertices = {0, static_cast<UINT>(vertex_size), 12};
    built.lean.indices = {0, static_cast<UINT>(index_size), wide ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT};
    g_job.built.push_back(built);
    at = (at + size + 15) & ~15ull;
    return Lean::State::Coming;
}

// Sur un fil à part : boîtes des objets recopiés, et leurs modèles allégés.
void measure() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const list_state::Ours ours;  // nos tampons ne sont pas ceux du jeu
    struct Found {
        bool known;
        Box box;
        uint64_t content;
        Lean::State lean;  // None : pas demandé, ou plus de place cette fois
    };
    std::vector<Found> boxes;
    UINT64 upload_at = 0;
    if (std::any_of(g_job.wants.begin(), g_job.wants.end(), [](const Want& w) { return w.lean; }) && !make_upload()) {
        g_lean_failed = true;
        diag::log("modèles allégés : mémoire refusée, inactifs");
    }
    for (const Want& want : g_job.wants) {
        capture::mesh_bounds::Mesh mesh;
        mesh.position = {g_job.data + want.vertices, want.vertex_bytes, want.key.stride, want.key.offset,
                         want.key.format};
        mesh.indices = g_job.data + want.indices;
        mesh.wide = want.key.wide;
        mesh.index_bytes = static_cast<size_t>(want.key.index_bytes());
        mesh.count = want.key.count;
        mesh.base = want.key.base;
        Box box;
        const bool known = capture::mesh_bounds::model_box(mesh, box);
        const Lean::State lean =
            known && want.lean && !g_lean_failed ? prepare(want, mesh, upload_at) : Lean::State::None;
        boxes.push_back({known, box, known ? content_of(mesh) : 0, lean});
    }
    const unsigned frame = g_frame.load();
    const std::unique_lock lock(g_mutex);
    for (size_t i = 0; i < boxes.size(); ++i) {
        const auto found = g_meshes.find(g_job.wants[i].key);
        if (found == g_meshes.end() || found->second.id != g_job.wants[i].id) continue;  // oublié entre-temps
        Mesh& mesh = found->second;
        const auto& [known, box, content, lean] = boxes[i];
        if (mesh.state == Mesh::State::Known) {
            ++g_rechecked;
            const bool same = known && std::memcmp(mesh.box.low, box.low, sizeof(box.low)) == 0 &&
                              std::memcmp(mesh.box.high, box.high, sizeof(box.high)) == 0 &&
                              // Le tri ne dépend que de la boîte ; le modèle allégé, de tout le contenu.
                              (mesh.content == content || mesh.lean.state == Lean::State::None ||
                               mesh.lean.state == Lean::State::Refused);
            if (!same && !g_broken.exchange(true)) {
                diag::log("tri des ombres : un objet a changé sans que ce soit vu, tri coupé pour cette partie");
            }
        }
        mesh.state = known ? Mesh::State::Known : Mesh::State::Refused;
        mesh.box = box;
        mesh.content = content;
        if (lean == Lean::State::Full) {
            mesh.lean_retry = frame + kLeanRetry;
            g_lean_starved = true;
        } else if (lean != Lean::State::None) {
            mesh.lean.state = lean;
        }
        mesh.measured = frame;
        mesh.queued = false;
    }
    g_busy = false;
}

// Recopie dans la carte les modèles allégés prêts. Un dessin qui s'en sert est enregistré après, donc envoyé après.
void place_built(ID3D12CommandQueue* queue) {
    const list_state::Ours ours;
    const std::vector<Built> built = std::exchange(g_job.built, {});
    g_job.wants.clear();
    const std::unique_lock lock(g_mutex);
    bool sent = SUCCEEDED(g_job.allocator->Reset()) && SUCCEEDED(g_job.list->Reset(g_job.allocator.Get(), nullptr));
    if (sent) {
        for (const Built& b : built) {
            g_job.list->CopyBufferRegion(g_store.buffer(b.lean.place), b.lean.place.offset, g_job.upload.Get(), b.from,
                                         b.size);
        }
        sent = send(queue, g_job.list.Get(), g_job.fence.Get(), ++g_job.value);
    }
    g_job.pending = sent;
    if (!sent) g_lean_failed = true;
    for (const Built& b : built) {
        const auto found = g_meshes.find(b.key);
        if (!sent || found == g_meshes.end() || found->second.id != b.id ||
            found->second.lean.state != Lean::State::Coming) {
            g_store.retire(b.lean.place, g_frame.load(std::memory_order_relaxed));  // oublié entre-temps
            continue;
        }
        Lean& lean = found->second.lean;
        lean = b.lean;
        lean.vertices.BufferLocation = g_store.buffer(lean.place)->GetGPUVirtualAddress() + lean.place.offset;
        lean.indices.BufferLocation = lean.vertices.BufferLocation + lean.vertices.SizeInBytes;
    }
}

// Reprend la place des modèles qui ne servent plus ; redessinés un jour, ils seront préparés de nouveau.
void evict_locked(unsigned frame) {
    if (!g_lean_starved || frame - g_last_evict < kEvictEvery) return;
    g_lean_starved = false;
    g_last_evict = frame;
    for (auto& [key, mesh] : g_meshes) {
        if (mesh.lean.state != Lean::State::Ready || frame - mesh.lean_used.load(std::memory_order_relaxed) < kLeanIdle) {
            continue;
        }
        g_store.retire(mesh.lean.place, frame);  // les images en route peuvent encore la lire
        mesh.lean = {};
        ++g_evicted;
    }
}

void start_job(ID3D12CommandQueue* queue) {
    const unsigned frame = g_frame.load();
    {
        const std::shared_lock lock(g_mutex);
        if (g_waiting.empty()) return;
    }
    const list_state::Ours ours;
    if (!g_job.data) {
        g_job.data = static_cast<const unsigned char*>(make_readback(kReadback, g_job.readback));
        if (!g_job.data || !make_list(g_job.allocator, g_job.list, g_job.fence)) {
            g_job.failed = true;
            diag::log("tri des ombres : recopie impossible à préparer, tri inactif");
            return;
        }
    }
    struct Copy {
        ID3D12Resource* from;
        UINT64 from_at, to_at, size;
    };
    std::vector<Copy> copies;
    g_job.wants.clear();
    {
        const std::unique_lock lock(g_mutex);
        std::map<std::pair<Address, UINT>, UINT64> placed;  // sommets partagés entre plusieurs objets
        UINT64 bytes = 0;
        std::vector<Key> later;
        for (const Key& key : g_waiting) {
            const auto found = g_meshes.find(key);
            if (found == g_meshes.end() || !found->second.vertex_buffer) continue;  // oublié, ou déjà recopié
            Mesh& mesh = found->second;
            const auto shared = placed.find({key.vertices, mesh.vertex_bytes});
            const UINT64 more = key.index_bytes() + 32 + (shared == placed.end() ? mesh.vertex_bytes : 0);
            // Des sommets déjà pris pour un autre objet ne coûtent que les indices : tous leurs objets en profitent.
            const UINT64 limit = shared == placed.end() ? kPerJob : kReadback;
            if (frame - mesh.asked < kWait || (bytes && bytes + more > limit)) {
                later.push_back(key);
                continue;
            }
            const auto place = [&](ID3D12Resource* from, UINT64 at, UINT64 size) {
                const UINT64 to = (bytes + 15) & ~15ull;
                copies.push_back({from, at, to, size});
                bytes = to + size;
                return to;
            };
            const UINT64 vertices = shared != placed.end()
                                        ? shared->second
                                        : place(mesh.vertex_buffer.Get(), mesh.vertex_at, mesh.vertex_bytes);
            placed[{key.vertices, mesh.vertex_bytes}] = vertices;
            const UINT64 indices = place(mesh.index_buffer.Get(), mesh.index_at, key.index_bytes());
            const bool lean = g_lean_learning && g_lean_room && mesh.lean.state == Lean::State::None &&
                              frame >= mesh.lean_retry;
            g_job.wants.push_back({key, mesh.id, vertices, indices, mesh.vertex_bytes, lean});
            g_job.held.push_back(std::move(mesh.vertex_buffer));
            g_job.held.push_back(std::move(mesh.index_buffer));
        }
        g_waiting = std::move(later);
    }
    if (copies.empty()) return;
    bool sent = SUCCEEDED(g_job.allocator->Reset()) && SUCCEEDED(g_job.list->Reset(g_job.allocator.Get(), nullptr));
    if (sent) {
        // Entre deux envois, un tampon est revenu à l'état commun : la copie le lit sans barrière.
        for (const Copy& c : copies) {
            g_job.list->CopyBufferRegion(g_job.readback.Get(), c.to_at, c.from, c.from_at, c.size);
        }
        sent = send(queue, g_job.list.Get(), g_job.fence.Get(), ++g_job.value);
    }
    g_job.pending = sent;
    g_job.failed = !sent;
    if (!sent) diag::log("tri des ombres : recopie refusée, tri inactif");
}

void end_check() {
    Questions& q = g_questions;
    q.phase = Questions::Phase::Off;
    g_checking = false;
    {
        const std::unique_lock lock(g_mutex);
        std::copy(std::begin(q.checks), std::end(q.checks), g_last_checks);
    }
    for (const Check& check : q.checks) {
        diag::log("tri %s, vérification sur %u images : %u dessins dehors dont %u visibles (erreurs, %u par "
                  "matrice réécrite) ; %u dessins gardés dont %u visibles",
                  &check == q.checks ? "des ombres" : "de l'image", check.frames, check.outside, check.wrong,
                  check.late, check.inside, check.shown);
    }
}

void start_check() {
    Questions& q = g_questions;
    if (q.phase != Questions::Phase::Off) return;
    if (!q.data) {
        const list_state::Ours ours;
        D3D12_QUERY_HEAP_DESC desc{};
        desc.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
        desc.Count = kQueries;
        if (SUCCEEDED(g_device->CreateQueryHeap(&desc, IID_PPV_ARGS(&q.heap))) &&
            make_list(q.allocator, q.list, q.fence)) {
            q.data = static_cast<const UINT64*>(make_readback(kQueries * sizeof(UINT64), q.readback));
        }
        if (!q.data) {
            diag::log("tri des ombres : vérification impossible à préparer");
            return;
        }
    }
    q.checks[0] = q.checks[1] = {};
    q.left = kCheckFrames;
    q.explained = 0;
    q.used = 0;
    q.phase = Questions::Phase::Asking;
    g_checking = true;
}

bool read_matrix(Address address, float (&out)[16]) {
    return address && capture::constants::read(address, out, sizeof(out));
}

// Projection x vue de la caméra à cette adresse.
bool read_camera(Address address, float (&out)[16]) {
    float rows[32];  // vue, puis projection
    if (!address || !capture::constants::read(address, rows, sizeof(rows))) return false;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) sum += rows[16 + i * 4 + k] * rows[k * 4 + j];
            out[i * 4 + j] = sum;
        }
    }
    return true;
}

// L'image interrogée est enregistrée : les matrices ont-elles changé depuis le calcul ?
void read_again() {
    Questions& q = g_questions;
    const UINT used = (std::min)(q.used.load(), kQueries);
    for (UINT i = 0; i < used; ++i) {
        Questions::Asked& a = q.asked[i];
        if (!a.outside) continue;
        float world[16], camera[16];
        if (!read_matrix(a.world_address, world) ||
            !(a.view ? read_camera(a.camera_address, camera) : read_matrix(a.camera_address, camera))) {
            continue;
        }
        a.world_moved = std::memcmp(world, a.world, sizeof(world)) != 0;
        a.camera_moved = std::memcmp(camera, a.camera, sizeof(camera)) != 0;
        a.outside_later = a.view ? capture::mesh_bounds::outside_view(a.box, world, camera, kMargin)
                                 : capture::mesh_bounds::outside(a.box, world, camera, kMargin);
    }
}

void explain(const Questions::Asked& a, UINT64 pixels) {
    constexpr unsigned kMost = 20;
    if (g_questions.explained++ >= kMost) return;
    const auto row = [](const float (&m)[16], int i) { return m + i * 4; };
    diag::log("tri %s, erreur : shader %016llx, %u indices, %llu pixels ; matrice de l'objet %s, caméra %s, jugé %s avec "
              "les valeurs finales ; boîte mesurée il y a %u images (%.3g %.3g %.3g)-(%.3g %.3g %.3g) ; objet en %.2f "
              "%.2f %.2f ; w %.3g %.3g %.3g %.3g",
              a.view ? "de l'image" : "des ombres", static_cast<unsigned long long>(a.print), a.key.count,
              static_cast<unsigned long long>(pixels), a.world_moved ? "RÉÉCRITE" : "inchangée",
              a.camera_moved ? "RÉÉCRITE" : "inchangée", a.outside_later ? "dehors" : "DEDANS", a.age, a.box.low[0],
              a.box.low[1], a.box.low[2], a.box.high[0], a.box.high[1], a.box.high[2], a.world[3], a.world[7], a.world[11],
              row(a.camera, 3)[0], row(a.camera, 3)[1], row(a.camera, 3)[2], row(a.camera, 3)[3]);
}

// Une image interrogée, quelques images d'attente (ses listes sont alors toutes envoyées), puis les réponses.
void advance_check(ID3D12CommandQueue* queue) {
    Questions& q = g_questions;
    using Phase = Questions::Phase;
    if (q.phase == Phase::Asking) {
        g_checking = false;
        read_again();
        q.phase = Phase::Settling;
        q.since = 0;
    } else if (q.phase == Phase::Settling && ++q.since >= kWait) {
        const UINT used = (std::min)(q.used.load(), kQueries);
        const list_state::Ours ours;
        bool sent = SUCCEEDED(q.allocator->Reset()) && SUCCEEDED(q.list->Reset(q.allocator.Get(), nullptr));
        if (sent && used) {
            q.list->ResolveQueryData(q.heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, 0, used, q.readback.Get(), 0);
        }
        sent = sent && send(queue, q.list.Get(), q.fence.Get(), ++q.value);
        if (!sent) {
            end_check();
            return;
        }
        q.phase = Phase::Resolving;
    } else if (q.phase == Phase::Resolving && q.fence->GetCompletedValue() >= q.value) {
        const UINT used = (std::min)(q.used.load(), kQueries);
        for (UINT i = 0; i < used; ++i) {
            const bool seen = q.data[i] != 0;
            Check& check = q.checks[q.asked[i].view ? 1 : 0];
            ++(q.asked[i].outside ? check.outside : check.inside);
            if (seen) ++(q.asked[i].outside ? check.wrong : check.shown);
            if (seen && q.asked[i].outside) {
                if (!q.asked[i].outside_later) ++check.late;
                explain(q.asked[i], q.data[i]);
            }
        }
        for (Check& check : q.checks) ++check.frames;
        if (--q.left == 0) {
            end_check();
            return;
        }
        q.used = 0;
        q.phase = Phase::Asking;
        g_checking = true;
    }
}

void read_command() {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\shadowtrim.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return;  // déjà prise : la surveillance répond avec un peu de retard
    const bool check = word == "check";
    const bool view = word == "view" || word == "noview";
    const bool lean = word == "lean" || word == "nolean";
    if (word != "on" && word != "off" && !check && !view && !lean) return;
    diag::log("tri des ombres : demande « %s »", word.c_str());
    if (check) {
        start_check();
    } else if (view) {
        g_view_on = word == "view";
    } else if (lean) {
        g_lean_order = word == "lean" ? Order::On : Order::Off;
    } else {
        g_on = word == "on";
    }
}

// Projection x vue de la caméra branchée, gardée tant que l'adresse ne change pas.
bool read_view(Address address, List& list) {
    if (address && address == list.view_address) return true;
    list.view_address = 0;
    if (!read_camera(address, list.view)) return false;
    list.view_address = address;
    return true;
}

}  // namespace

void on_device(ID3D12Device* device, bool wanted) {
    if (!wanted) return;
    g_device = device;
    g_ready = true;
    diag::log("tri des ombres : prêt");
}

bool ready() { return g_ready; }

void limit_lean_memory(uint64_t block_size, size_t blocks) {
    g_store.block_size = block_size;
    g_store.block_count = blocks;
}

void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc) {
    if (!g_ready || list_state::ours_active()) return;
    std::vector<Address> replaced;
    const std::unique_lock lock(g_mutex);
    g_buffers.add(buffer, desc, &replaced);
    for (const Address address : replaced) forget_users_locked(address, 0, UINT64_MAX);
}

void on_copy(ID3D12Resource* target, UINT64 offset, UINT64 size) {
    if (!g_ready || !target || list_state::ours_active()) return;
    const Address begin = target->GetGPUVirtualAddress();  // 0 : une texture
    if (!begin) return;
    {
        const std::shared_lock lock(g_mutex);
        if (!g_users.count(begin)) return;
    }
    const std::unique_lock lock(g_mutex);
    forget_users_locked(begin, begin + offset, size ? begin + offset + size : UINT64_MAX);
}

void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print,
                 uint64_t pixel_print) {
    if (!g_ready) return;
    const bool view =
        std::find(std::begin(kViewShaders), std::end(kViewShaders), vertex_print) != std::end(kViewShaders);
    // Un étage entre les sommets et les pixels pourrait déplacer l'objet, ou écrire ailleurs.
    const bool plain = !desc.HS.pShaderBytecode && !desc.DS.pShaderBytecode && !desc.GS.pShaderBytecode &&
                       desc.StreamOutput.NumEntries == 0;
    const bool known =
        plain && (view || std::find(std::begin(kShaders), std::end(kShaders), vertex_print) != std::end(kShaders));
    const Element position = known ? capture::vertex_input::read_layout(desc.InputLayout).position : Element{};
    const auto among = [](const auto& prints, uint64_t print) {
        return std::find(std::begin(prints), std::end(prints), print) != std::end(prints);
    };
    const bool lean = among(kLeanShaders, vertex_print) && among(kLeanPixels, pixel_print) &&
                      position.format == DXGI_FORMAT_R32G32B32_FLOAT && position.offset == 0 &&
                      desc.PrimitiveTopologyType == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    const std::unique_lock lock(g_mutex);
    if (position.slot < kSlots && capture::mesh_bounds::known_position(position.format)) {
        g_pipelines[pipeline] = {position, view, lean, vertex_print};
    } else if (!g_pipelines.erase(pipeline)) {  // une adresse peut resservir
        return;
    }
    g_pipelines_version.fetch_add(1, std::memory_order_release);
}

void forget_all() {
    if (!g_ready) return;
    const std::unique_lock lock(g_mutex);
    forget_all_locked();
}

void on_list_reset(const void* list) {
    if (g_ready) list_of(list) = List{};
}

void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth) {
    if (!g_ready) return;
    List& state = list_of(list);
    state.size = 0;
    state.tested = false;  // le jeu pose le viewport après les cibles
    if (!color || !depth) return;
    const D3D12_RESOURCE_DESC desc = color->GetDesc();
    if (desc.Format == DXGI_FORMAT_R32_FLOAT && desc.Width == desc.Height && desc.Width >= 2048 &&
        depth->GetDesc().Format == DXGI_FORMAT_R32_TYPELESS) {
        state.size = static_cast<float>(desc.Width);
    }
}

void on_viewport(const void* list, const D3D12_VIEWPORT& viewport) {
    if (!g_ready) return;
    List& state = list_of(list);
    if (state.size == 0) return;
    const float half = state.size / 2;
    const bool right = viewport.TopLeftX == half, low = viewport.TopLeftY == half;
    state.tested = viewport.Width == half && viewport.Height == half && (right || viewport.TopLeftX == 0) &&
                   (low || viewport.TopLeftY == 0) && !(right && low);
}

void on_vertex_buffers(const void* list, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
    if (!g_ready || list_state::ours_active()) return;
    List& state = list_of(list);
    for (UINT i = 0; i < count && first + i < kSlots; ++i) {
        state.vertices[first + i] = views ? views[i] : D3D12_VERTEX_BUFFER_VIEW{};
    }
}

void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view) {
    if (!g_ready || list_state::ours_active()) return;
    list_of(list).indices = view ? *view : D3D12_INDEX_BUFFER_VIEW{};
}

void on_topology(const void* list, D3D12_PRIMITIVE_TOPOLOGY topology) {
    if (!g_ready || list_state::ours_active()) return;
    list_of(list).topology = topology;
}

bool skip_draw(ID3D12GraphicsCommandList* list, const void* pipeline, UINT count, UINT instances, UINT first, INT base,
               Swap* swap) {
    if (!g_ready || count < kLeast || instances != 1 || g_broken.load(std::memory_order_relaxed) ||
        list_state::ours_active()) {
        return false;
    }
    List& now = list_of(list);
    const bool checking = g_checking.load(std::memory_order_relaxed);
    const bool learning = g_learning.load(std::memory_order_relaxed);
    const bool lean_learning = g_lean_learning.load(std::memory_order_relaxed);
    if (!now.tested && !learning && !checking && !lean_learning) return false;
    const Pipeline& shader = pipeline_of(pipeline);
    if (shader.position.slot >= kSlots) return false;
    const unsigned frame = g_frame.load(std::memory_order_relaxed);
    Key key;
    UINT vertex_bytes = 0;
    Box box;
    bool known = false, ask = false, view = false, lean_possible = false;
    Lean lean;
    UINT slot = 0;
    uint64_t print = 0;
    unsigned age = 0;
    {
        view = shader.view;
        print = shader.print;
        lean_possible = lean_learning && shader.lean && now.topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        if (!lean_possible && (view ? !learning && !checking : !now.tested)) return false;
        const Element& element = shader.position;
        slot = element.slot;
        const D3D12_VERTEX_BUFFER_VIEW& vertices = now.vertices[slot];
        vertex_bytes = vertices.SizeInBytes;
        key.wide = now.indices.Format == DXGI_FORMAT_R32_UINT;
        const UINT64 width = key.wide ? 4 : 2;
        if (!vertices.BufferLocation || !now.indices.BufferLocation ||
            (static_cast<UINT64>(first) + count) * width > now.indices.SizeInBytes) {
            return false;
        }
        key.indices = now.indices.BufferLocation + first * width;
        key.vertices = vertices.BufferLocation;
        key.count = count;
        key.stride = vertices.StrideInBytes;
        key.offset = element.offset;
        key.format = element.format;
        key.base = base;
        const std::shared_lock lock(g_mutex);
        const auto mesh = g_meshes.find(key);
        if (mesh == g_meshes.end()) {
            ask = true;
        } else if (mesh->second.state == Mesh::State::Known) {
            known = true;
            box = mesh->second.box;
            age = frame - mesh->second.measured;
            unsigned next = g_next_recheck.load(std::memory_order_relaxed);
            ask = !mesh->second.queued && frame - mesh->second.measured > kRecheckAfter && frame >= next &&
                  g_next_recheck.compare_exchange_strong(next, frame + kRecheckEvery);
            if (lean_possible) {
                lean = mesh->second.lean;
                if (mesh->second.lean_used.load(std::memory_order_relaxed) != frame) {
                    mesh->second.lean_used.store(frame, std::memory_order_relaxed);
                }
                if (lean.state == Lean::State::None) {
                    if (!g_lean_room.load(std::memory_order_relaxed)) {
                        g_lean_starved.store(true, std::memory_order_relaxed);
                    } else if (!mesh->second.queued && frame >= mesh->second.lean_retry) {
                        ask = true;
                    }
                }
            }
        }
    }
    if (ask) {
        const std::unique_lock lock(g_mutex);
        ask_locked(key, vertex_bytes);
    }
    if (!known) return false;
    // Dessin gardé : avec le modèle allégé s'il est prêt.
    const auto keep = [&] {
        if (swap && !checking && lean_possible && lean.state == Lean::State::Ready &&
            g_lean.load(std::memory_order_relaxed)) {
            *swap = {slot, lean.count, lean.vertices, lean.indices, now.vertices[slot], now.indices};
            g_lean_draws.fetch_add(1, std::memory_order_relaxed);
            g_lean_before.fetch_add(count, std::memory_order_relaxed);
            g_lean_after.fetch_add(lean.count, std::memory_order_relaxed);
        }
        return false;
    };
    const bool sorted = view ? learning || checking : now.tested;
    if (!sorted || (!checking && !(view ? g_view : g_active).load(std::memory_order_relaxed))) return keep();
    const Address world_address = list_state::current_cbv(list, list_state::kGraphics, kWorldRoot);
    if (view) {
        if (!read_view(list_state::current_cbv(list, list_state::kGraphics, kViewRoot), now)) return keep();
    } else {
        const Address light_address = list_state::current_cbv(list, list_state::kGraphics, kLightRoot);
        if (light_address != now.light_address || !light_address) {
            now.light_address = 0;
            if (!read_matrix(light_address, now.light)) return keep();
            now.light_address = light_address;
        }
    }
    float world[16];
    if (!read_matrix(world_address, world)) return keep();
    const bool outside = view ? capture::mesh_bounds::outside_view(box, world, now.view, kMargin)
                              : capture::mesh_bounds::outside(box, world, now.light, kMargin);
    Tally& tally = g_tallies[view ? 1 : 0];
    tally.tested.fetch_add(1, std::memory_order_relaxed);
    if (checking) {
        const UINT query = g_questions.used.fetch_add(1);
        if (query < kQueries) {
            Questions::Asked& asked = g_questions.asked[query];
            asked = {};
            asked.outside = outside;
            asked.view = view;
            if (outside) {
                asked.print = print;
                asked.key = key;
                asked.box = box;
                asked.age = age;
                asked.world_address = world_address;
                asked.camera_address = view ? now.view_address : now.light_address;
                std::memcpy(asked.world, world, sizeof(world));
                std::memcpy(asked.camera, view ? now.view : now.light, sizeof(asked.camera));
            }
            list->BeginQuery(g_questions.heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, query);
            t_query = query;
        }
        return false;
    }
    if (!outside) return keep();
    tally.skipped.fetch_add(1, std::memory_order_relaxed);
    tally.indices.fetch_add(count, std::memory_order_relaxed);
    return true;
}

void after_draw(ID3D12GraphicsCommandList* list) {
    if (t_query >= kQueries) return;
    list->EndQuery(g_questions.heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, t_query);
    t_query = kQueries;
}

void on_present(ID3D12CommandQueue* queue, bool wanted, const Measured* measured, bool lean) {
    if (!g_ready || !queue) return;
    ++g_frame;
    advance_check(queue);
    read_command();
    const bool checking = g_questions.phase != Questions::Phase::Off;
    const bool possible = !checking && !g_broken && !g_job.failed;
    g_active = (measured ? measured->shadows : wanted && g_on) && possible;
    g_view = (measured ? measured->view : wanted && g_view_on) && possible;
    g_learning = (measured ? measured->learn_view : wanted && g_view_on) || checking;
    const bool lean_on = wanted && (g_lean_order == Order::None ? lean : g_lean_order == Order::On);
    g_lean = (measured ? measured->lean : lean_on) && possible && !g_lean_failed;
    g_lean_learning = (measured && measured->learn_lean || lean_on) && possible && !g_lean_failed;
    {
        const std::unique_lock lock(g_mutex);
        const unsigned frame = g_frame.load(std::memory_order_relaxed);
        g_store.tick(frame);
        evict_locked(frame);
        g_lean_room = g_store.room();
    }
    if (g_job.failed || g_busy) return;
    if (g_job.pending) {
        if (g_job.fence->GetCompletedValue() < g_job.value) return;
        g_job.pending = false;
        g_job.held.clear();
        if (!g_job.wants.empty()) {  // vide : c'était l'envoi des modèles allégés
            g_busy = true;
            std::thread(measure).detach();
            return;
        }
    }
    if (g_job.built.empty()) {
        start_job(queue);
    } else {
        place_built(queue);
    }
}

Check last_check(bool view) {
    const std::shared_lock lock(g_mutex);
    return g_last_checks[view ? 1 : 0];
}

Counts take() {
    Counts counts;
    counts.shadows = g_tallies[0].take();
    counts.view = g_tallies[1].take();
    counts.broken = g_broken;
    counts.lean_draws = g_lean_draws.exchange(0);
    counts.lean_before = g_lean_before.exchange(0);
    counts.lean_after = g_lean_after.exchange(0);
    const std::unique_lock lock(g_mutex);
    counts.lean_bytes = g_store.used();
    counts.forgotten = std::exchange(g_forgotten, 0);
    counts.rechecked = std::exchange(g_rechecked, 0);
    counts.lean_evicted = std::exchange(g_evicted, 0);
    const bool room = g_store.room();
    for (const auto& [key, mesh] : g_meshes) {
        counts.lean_ready += mesh.lean.state == Lean::State::Ready;
        counts.lean_refused += mesh.lean.state == Lean::State::Refused;
        counts.lean_starved += mesh.lean.state == Lean::State::None && mesh.lean_used && (mesh.lean_retry || !room);
        ++(mesh.state == Mesh::State::Known     ? counts.known
           : mesh.state == Mesh::State::Refused ? counts.refused
                                                : counts.waiting);
    }
    return counts;
}

}  // namespace shadow_trim
