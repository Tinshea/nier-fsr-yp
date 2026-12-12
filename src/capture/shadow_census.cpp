#include "capture/shadow_census.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "capture/constants.h"
#include "capture/mesh_bounds.h"
#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/list_state.h"
#include "fsr/shadow_schedule.h"

namespace capture::shadow_census {
namespace {

using Microsoft::WRL::ComPtr;
using Address = D3D12_GPU_VIRTUAL_ADDRESS;

constexpr UINT kSlots = 4;                   // flux de sommets suivis
constexpr UINT kWorldRoot = 11;              // cb11 des vertex shaders : matrices de l'objet
constexpr UINT kLightRoot = 5;               // cb5 : monde -> cascade
constexpr UINT64 kMaxBytes = 1024ull << 20;  // recopiés en tout
constexpr size_t kMaxDraws = 20000;
constexpr unsigned kMaxFailures = 60;

bool g_enabled = false;
ComPtr<ID3D12Device> g_device;
std::atomic<bool> g_recording{false};

// Emplacement d'un élément de sommet.
struct Element {
    UINT slot = kSlots;  // kSlots : absent
    UINT offset = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};
struct Layout {
    uint64_t print = 0;
    Element position, joints, weights;
};
struct Buffer {
    UINT64 size;
    ID3D12Resource* resource;  // sans référence : valable tant que le jeu s'en sert
};
struct Used {
    UINT64 size;
    ComPtr<ID3D12Resource> resource;
};
struct Draw {
    unsigned cascade = 0;
    Layout layout;
    bool indexed = true;
    UINT count = 0, instances = 0, first = 0;
    INT base = 0;
    std::array<D3D12_VERTEX_BUFFER_VIEW, kSlots> vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
    float light[16] = {};
    std::vector<float> matrices;
};

std::mutex g_mutex;  // protège ce qui suit
std::unordered_map<const void*, Layout> g_layouts;
std::map<Address, Buffer> g_buffers;
std::map<Address, Used> g_used;  // tampons de l'image relevée
std::vector<Draw> g_draws;
float g_block[shadow_schedule::kFloats] = {};
bool g_has_block = false;
camera::Block g_camera{};
bool g_has_camera = false;
unsigned g_unreadable = 0;

struct List {
    float size = 0;  // côté de la texture des cascades, 0 : autre cible
    D3D12_VIEWPORT viewport{};
    std::array<D3D12_VERTEX_BUFFER_VIEW, kSlots> vertices{};
    D3D12_INDEX_BUFFER_VIEW indices{};
};
thread_local std::unordered_map<const void*, List> t_lists;

// Morceau d'un tampon du jeu, recopié à `at` dans notre tampon de lecture.
struct Piece {
    Address begin = 0, end = 0;
    UINT64 at = 0;
    ComPtr<ID3D12Resource> source;
    UINT64 source_offset = 0;
};
struct Job {
    std::wstring path;
    std::vector<Draw> draws;
    std::vector<Piece> pieces;  // par adresse croissante
    float block[shadow_schedule::kFloats] = {};
    camera::Block camera{};
    unsigned unreadable = 0;
    UINT64 bytes = 0, left_out = 0;
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
};
// Fil d'affichage seulement.
std::unique_ptr<Job> g_job;
std::wstring g_path;
unsigned g_failures = 0;

std::wstring folder() { return diag::directory() + L"nier_fsr_bench\\"; }

double megabytes(UINT64 bytes) { return static_cast<double>(bytes) / 1048576.0; }

// Taille d'un élément de sommet, 0 si inconnue.
UINT format_size(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
            return 16;
        case DXGI_FORMAT_R32G32B32_FLOAT:
            return 12;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R32G32_FLOAT:
            return 8;
        case DXGI_FORMAT_R8G8B8A8_UINT:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_SNORM:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R16G16_FLOAT:
        case DXGI_FORMAT_R16G16_UNORM:
        case DXGI_FORMAT_R16G16_SNORM:
            return 4;
        default:
            return 0;
    }
}

const unsigned char* find(const Job& job, const unsigned char* data, Address address, UINT64 size) {
    auto piece = std::upper_bound(job.pieces.begin(), job.pieces.end(), address,
                                  [](Address a, const Piece& p) { return a < p.begin; });
    if (!data || piece == job.pieces.begin()) return nullptr;
    --piece;
    return address + size <= piece->end ? data + piece->at + (address - piece->begin) : nullptr;
}

mesh_bounds::Stream stream(const Job& job, const unsigned char* data, const Draw& draw, const Element& element) {
    mesh_bounds::Stream out;
    if (element.slot >= kSlots) return out;
    const D3D12_VERTEX_BUFFER_VIEW& view = draw.vertices[element.slot];
    out.data = view.SizeInBytes ? find(job, data, view.BufferLocation, view.SizeInBytes) : nullptr;
    out.size = out.data ? view.SizeInBytes : 0;
    out.stride = view.StrideInBytes;
    out.offset = element.offset;
    out.format = element.format;
    return out;
}

void print(std::FILE* file, const char* name, const float* values, size_t count) {
    std::fprintf(file, "%s", name);
    for (size_t i = 0; i < count; ++i) std::fprintf(file, " %.9g", values[i]);
    std::fprintf(file, "\n");
}

void print(std::FILE* file, const mesh_bounds::Box& box) {
    for (int i = 0; i < 3; ++i) std::fprintf(file, " %.6g %.6g", box.low[i], box.high[i]);
}

// Une ligne par dessin. Faux si sa boîte est inconnue : la ligne dit alors ce qui manquait.
bool print(std::FILE* file, const Job& job, const unsigned char* data, const Draw& draw) {
    mesh_bounds::Mesh mesh;
    mesh.position = stream(job, data, draw, draw.layout.position);
    mesh.joints = stream(job, data, draw, draw.layout.joints);
    mesh.weights = stream(job, data, draw, draw.layout.weights);
    mesh.count = draw.count;
    mesh.base = draw.base;
    mesh.instances = draw.instances;
    mesh.matrices = draw.matrices.empty() ? nullptr : draw.matrices.data();
    mesh.rows = draw.matrices.size() / 4;
    char kind = 's';
    if (draw.layout.joints.slot < kSlots) {
        mesh.kind = mesh_bounds::Kind::Skinned;
        kind = 'k';
    } else if (draw.instances > 1) {
        mesh.kind = mesh_bounds::Kind::Instanced;
        kind = 'i';
    }
    Address key = draw.vertices[0].BufferLocation;
    bool complete = data != nullptr;
    if (draw.indexed) {
        mesh.wide = draw.indices.Format == DXGI_FORMAT_R32_UINT;
        const UINT64 width = mesh.wide ? 4 : 2;
        key = draw.indices.BufferLocation + draw.first * width;
        mesh.index_bytes = static_cast<size_t>(draw.count * width);
        if ((static_cast<UINT64>(draw.first) + draw.count) * width <= draw.indices.SizeInBytes) {
            mesh.indices = find(job, data, key, mesh.index_bytes);
        }
        complete = complete && mesh.indices != nullptr;
    }
    mesh_bounds::Box exact, loose;
    const bool known = complete && mesh_bounds::compute(mesh, draw.light, exact, loose);
    std::fprintf(file, "draw %u %016llx %c %u %u %llx", draw.cascade, static_cast<unsigned long long>(draw.layout.print),
                 kind, draw.count, draw.instances, static_cast<unsigned long long>(key));
    if (known) {
        print(file, exact);
        if (!loose.empty()) print(file, loose);
    } else {
        std::fprintf(file, " ? formats %d/%d/%d data %d%d%d indices %d rows %zu", static_cast<int>(mesh.position.format),
                     static_cast<int>(mesh.joints.format), static_cast<int>(mesh.weights.format),
                     mesh.position.data != nullptr, mesh.joints.data != nullptr, mesh.weights.data != nullptr,
                     mesh.indices != nullptr, mesh.rows);
    }
    std::fprintf(file, "\n");
    return known;
}

// Sur un fil à part : boîtes de tous les dessins, puis le fichier.
void write(std::unique_ptr<Job> job) {
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(job->bytes)};
    if (FAILED(job->readback->Map(0, &range, &mapped))) mapped = nullptr;
    const auto* data = static_cast<const unsigned char*>(mapped);
    const std::wstring part = job->path + L".part";
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, part.c_str(), L"wb") != 0 || !file) {
        diag::log("relevé des ombres : fichier impossible à écrire");
        return;
    }
    print(file, "block", job->block, shadow_schedule::kFloats);
    print(file, "view", job->camera.view, 16);
    print(file, "projection", job->camera.projection, 16);
    unsigned unknown = 0;
    float shown[4][16] = {};
    for (const Draw& draw : job->draws) {
        // La matrice des dessins de chaque cascade, une fois (et de nouveau si elle change).
        if (std::memcmp(shown[draw.cascade], draw.light, sizeof(draw.light)) != 0) {
            std::memcpy(shown[draw.cascade], draw.light, sizeof(draw.light));
            print(file, ("light " + std::to_string(draw.cascade)).c_str(), draw.light, 16);
        }
        if (!print(file, *job, data, draw)) ++unknown;
    }
    std::fprintf(file, "end\n");
    const bool good = std::fflush(file) == 0 && !std::ferror(file);
    std::fclose(file);
    if (mapped) {
        const D3D12_RANGE nothing{0, 0};
        job->readback->Unmap(0, &nothing);
    }
    if (!good || !MoveFileExW(part.c_str(), job->path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        diag::log("relevé des ombres : écriture incomplète");
        return;
    }
    diag::log("relevé des ombres : %zu dessins, %u sans boîte, %u constantes illisibles, %.0f Mo recopiés, %.0f Mo laissés",
              job->draws.size(), unknown, job->unreadable, megabytes(job->bytes), megabytes(job->left_out));
}

// Garde en vie le tampon de cette adresse jusqu'à la recopie. g_mutex est tenu, le jeu vient de le brancher.
void use(Address address) {
    auto found = g_buffers.upper_bound(address);
    if (!address || found == g_buffers.begin()) return;
    --found;
    if (address >= found->first + found->second.size || g_used.count(found->first)) return;
    g_used[found->first] = {found->second.size, found->second.resource};
}

// Morceaux de tampons à recopier pour ces dessins, sans double. g_mutex est tenu.
void choose_pieces(Job& job) {
    std::vector<std::pair<Address, Address>> ranges;
    const auto want = [&](Address begin, UINT64 size) {
        if (begin && size) ranges.push_back({begin, begin + size});
    };
    for (const Draw& draw : job.draws) {
        for (const Element* e : {&draw.layout.position, &draw.layout.joints, &draw.layout.weights}) {
            if (e->slot < kSlots) want(draw.vertices[e->slot].BufferLocation, draw.vertices[e->slot].SizeInBytes);
        }
        if (draw.indexed) want(draw.indices.BufferLocation, draw.indices.SizeInBytes);
    }
    std::sort(ranges.begin(), ranges.end());
    for (const auto& [begin, end] : ranges) {
        auto found = g_used.upper_bound(begin);
        if (found == g_used.begin() || end > std::prev(found)->first + std::prev(found)->second.size) {
            job.left_out += end - begin;
            continue;
        }
        --found;
        Piece* last = job.pieces.empty() ? nullptr : &job.pieces.back();
        const bool joined = last && last->source == found->second.resource && begin <= last->end;
        if (joined && end <= last->end) continue;
        const UINT64 at = joined ? job.bytes : (job.bytes + 15) & ~15ull;
        const UINT64 more = joined ? end - last->end : end - begin;
        if (at + more > kMaxBytes) {
            job.left_out += more;
            continue;
        }
        if (joined) {
            last->end = end;
        } else {
            job.pieces.push_back({begin, end, at, found->second.resource, begin - found->first});
        }
        job.bytes = at + more;
    }
}

// L'image est finie et ses listes sont envoyées : recopie les sommets et les indices de ses dessins.
void start_copy(ID3D12CommandQueue* queue) {
    auto job = std::make_unique<Job>();
    job->path = g_path;
    {
        const std::lock_guard lock(g_mutex);
        job->draws.swap(g_draws);
        std::memcpy(job->block, g_block, sizeof(g_block));
        job->camera = g_camera;
        job->unreadable = g_unreadable;
        choose_pieces(*job);
        g_used.clear();
    }
    if (job->bytes == 0) {
        diag::log("relevé des ombres : aucun sommet à recopier (%zu dessins)", job->draws.size());
        return;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = job->bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    // Hors de g_mutex : ces créations repassent par nos interceptions.
    const list_state::Ours ours;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&job->readback))) ||
        FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&job->allocator))) ||
        FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, job->allocator.Get(), nullptr,
                                           IID_PPV_ARGS(&job->list))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&job->fence)))) {
        diag::log("relevé des ombres : recopie impossible à préparer (%.0f Mo)", megabytes(job->bytes));
        return;
    }
    // Entre deux envois, un tampon est revenu à l'état commun : la copie le lit sans barrière.
    for (const Piece& piece : job->pieces) {
        job->list->CopyBufferRegion(job->readback.Get(), piece.at, piece.source.Get(), piece.source_offset,
                                    piece.end - piece.begin);
    }
    if (FAILED(job->list->Close())) {
        diag::log("relevé des ombres : liste de recopie refusée");
        return;
    }
    ID3D12CommandList* lists[] = {job->list.Get()};
    queue->ExecuteCommandLists(1, lists);
    if (FAILED(queue->Signal(job->fence.Get(), 1))) {
        diag::log("relevé des ombres : fin de recopie inconnue");
        static_cast<void>(job.release());  // la carte peut encore lire : rien n'est libéré
        return;
    }
    g_job = std::move(job);
}

// Nom donné dans le fichier de demande : lettres, chiffres et _ seulement.
std::wstring requested() {
    std::ifstream file(folder() + L"shadowcensus.txt");
    std::string name;
    file >> name;
    std::wstring out;
    for (const char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            out += static_cast<wchar_t>(c);
        }
    }
    return out.empty() ? L"sans_nom" : out;
}

// Commence à relever l'image suivante.
void arm() {
    const std::lock_guard lock(g_mutex);
    g_draws.clear();
    g_used.clear();
    g_has_block = g_has_camera = false;
    g_unreadable = 0;
    g_recording = true;
}

}  // namespace

void on_device(ID3D12Device* device) {
    const std::wstring flag = diag::directory() + L"nier_fsr_shadowcensus.flag";
    if (GetFileAttributesW(flag.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    g_device = device;
    g_enabled = true;
    diag::log("relevé des ombres : prêt");
}

bool enabled() { return g_enabled; }

void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc) {
    D3D12_HEAP_PROPERTIES heap{};
    if (!g_enabled || FAILED(buffer->GetHeapProperties(&heap, nullptr)) || heap.Type == D3D12_HEAP_TYPE_READBACK) {
        return;
    }
    const Address address = buffer->GetGPUVirtualAddress();
    const std::lock_guard lock(g_mutex);
    // Comme capture/constants : les libérations sont inconnues, un nouveau tampon remplace tout ce qu'il recouvre.
    auto first = g_buffers.lower_bound(address);
    if (first != g_buffers.begin()) {
        const auto before = std::prev(first);
        if (before->first + before->second.size > address) first = before;
    }
    g_buffers.erase(first, g_buffers.lower_bound(address + desc.Width));
    g_buffers[address] = {desc.Width, buffer};
}

void on_pipeline(const void* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t vertex_print) {
    if (!g_enabled) return;
    constexpr UINT kAll = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
    Layout layout;
    layout.print = vertex_print;
    UINT next[kAll] = {};
    bool lost[kAll] = {};  // un format inconnu avant : la place des éléments suivants n'est plus sûre
    for (UINT i = 0; i < desc.InputLayout.NumElements; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& e = desc.InputLayout.pInputElementDescs[i];
        if (e.InputSlot >= kAll) continue;
        const bool append = e.AlignedByteOffset == D3D12_APPEND_ALIGNED_ELEMENT;
        const bool placed = !append || !lost[e.InputSlot];
        const UINT offset = append ? next[e.InputSlot] : e.AlignedByteOffset;
        const UINT size = format_size(e.Format);
        next[e.InputSlot] = offset + size;
        lost[e.InputSlot] = !placed || size == 0;
        if (!placed || e.SemanticIndex != 0 || e.InputSlot >= kSlots ||
            e.InputSlotClass != D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA) {
            continue;
        }
        const Element element{e.InputSlot, offset, e.Format};
        if (_stricmp(e.SemanticName, "POSITION") == 0) {
            layout.position = element;
        } else if (_stricmp(e.SemanticName, "BLENDINDICES") == 0) {
            layout.joints = element;
        } else if (_stricmp(e.SemanticName, "BLENDWEIGHT") == 0) {
            layout.weights = element;
        }
    }
    const std::lock_guard lock(g_mutex);
    g_layouts[pipeline] = layout;
}

void on_list_reset(const void* list) {
    if (g_enabled) t_lists.erase(list);
}

void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth) {
    if (!g_enabled) return;
    List& state = t_lists[list];
    state.size = 0;
    if (!color || !depth) return;
    const D3D12_RESOURCE_DESC desc = color->GetDesc();
    if (desc.Format == DXGI_FORMAT_R32_FLOAT && desc.Width == desc.Height && desc.Width >= 2048 &&
        depth->GetDesc().Format == DXGI_FORMAT_R32_TYPELESS) {
        state.size = static_cast<float>(desc.Width);
    }
}

void on_viewport(const void* list, const D3D12_VIEWPORT& viewport) {
    if (g_enabled) t_lists[list].viewport = viewport;
}

void on_vertex_buffers(const void* list, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
    if (!g_enabled || list_state::ours_active()) return;
    List& state = t_lists[list];
    for (UINT i = 0; i < count && first + i < kSlots; ++i) {
        state.vertices[first + i] = views ? views[i] : D3D12_VERTEX_BUFFER_VIEW{};
    }
}

void on_index_buffer(const void* list, const D3D12_INDEX_BUFFER_VIEW* view) {
    if (!g_enabled || list_state::ours_active()) return;
    t_lists[list].indices = view ? *view : D3D12_INDEX_BUFFER_VIEW{};
}

void on_cbv(UINT root, Address address) {
    if (!g_recording.load(std::memory_order_relaxed) || (root != 10 && root != 24) || !address) return;
    float block[shadow_schedule::kFloats];
    const std::lock_guard lock(g_mutex);
    // Le premier bloc branché après un dessin des ombres : celui de cette image.
    if (g_has_block || g_draws.empty() || !constants::read(address, block, sizeof(block)) ||
        !shadow_schedule::is_block(block)) {
        return;
    }
    std::memcpy(g_block, block, sizeof(block));
    g_has_block = true;
}

void on_camera(const camera::Block& block) {
    if (!g_recording.load(std::memory_order_relaxed)) return;
    const std::lock_guard lock(g_mutex);
    g_camera = block;
    g_has_camera = true;
}

void on_draw(const void* list, const void* pipeline, bool indexed, UINT count, UINT instances, UINT first, INT base) {
    if (!g_recording.load(std::memory_order_relaxed) || list_state::ours_active()) return;
    const auto state = t_lists.find(list);
    if (state == t_lists.end() || state->second.size == 0) return;
    const D3D12_VIEWPORT& view = state->second.viewport;
    const float half = state->second.size / 2;
    if (view.Width != half || view.Height != half) return;
    Address world = 0, light = 0;
    list_state::for_each_root(list, list_state::kGraphics, [&](const list_state::Param& param) {
        if (param.kind != list_state::Kind::Cbv) return;
        if (param.root == kWorldRoot) world = param.value;
        if (param.root == kLightRoot) light = param.value;
    });
    Draw draw;
    draw.cascade = (view.TopLeftX >= half ? 1u : 0u) + (view.TopLeftY >= half ? 2u : 0u);
    draw.indexed = indexed;
    draw.count = count;
    draw.instances = instances;
    draw.first = first;
    draw.base = base;
    draw.vertices = state->second.vertices;
    draw.indices = state->second.indices;
    const std::lock_guard lock(g_mutex);
    if (g_draws.size() >= kMaxDraws) return;
    const auto layout = g_layouts.find(pipeline);
    if (layout != g_layouts.end()) draw.layout = layout->second;
    if (!light || !constants::read(light, draw.light, sizeof(draw.light))) {
        ++g_unreadable;
        std::memset(draw.light, 0, sizeof(draw.light));
    }
    // 128 os de trois lignes, ou une matrice par instance (128 au plus), comme dans les shaders du jeu.
    const size_t rows = draw.layout.joints.slot < kSlots ? 384 : 4 * static_cast<size_t>((std::min)(instances, 128u));
    draw.matrices.resize(rows * 4);
    if (!world || rows == 0 || !constants::read(world, draw.matrices.data(), rows * 4 * sizeof(float))) {
        ++g_unreadable;
        draw.matrices.clear();
    }
    for (const D3D12_VERTEX_BUFFER_VIEW& vertices : draw.vertices) use(vertices.BufferLocation);
    if (indexed) use(draw.indices.BufferLocation);
    g_draws.push_back(std::move(draw));
}

void on_present(ID3D12CommandQueue* queue) {
    if (!g_enabled || !queue) return;
    if (g_job) {
        if (g_job->fence->GetCompletedValue() >= 1) {
            std::thread([job = std::move(g_job)]() mutable { write(std::move(job)); }).detach();
        }
        return;
    }
    if (g_recording.exchange(false)) {
        bool complete = false;
        {
            const std::lock_guard lock(g_mutex);
            complete = !g_draws.empty() && g_has_block && g_has_camera;
            if (!complete) {
                diag::log("relevé des ombres : image incomplète (%zu dessins, matrices %d, caméra %d)", g_draws.size(),
                          g_has_block, g_has_camera);
            }
        }
        if (complete) {
            start_copy(queue);
        } else if (++g_failures < kMaxFailures) {
            arm();
        }
        return;
    }
    static unsigned frames = 0;
    const std::wstring request = folder() + L"shadowcensus.txt";
    if (++frames % 30 != 0 || !diag::file_watch::exists(request)) return;
    const std::wstring name = requested();
    if (!DeleteFileW(request.c_str())) return;  // déjà prise : la surveillance répond avec un peu de retard
    g_path = folder() + L"shadowcensus_" + name + L".txt";
    g_failures = 0;
    diag::log("relevé des ombres : demandé");
    arm();
}

}  // namespace capture::shadow_census
