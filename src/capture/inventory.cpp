#include "capture/inventory.h"

#include <windows.h>

#include <atomic>
#include <cctype>
#include <cstring>
#include <map>
#include <cstdio>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "capture/constants.h"
#include "diag/log.h"
#include "fsr/compute_region.h"
#include "fsr/list_state.h"
#include "fsr/shadow_once.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace capture::inventory {
namespace {

namespace slot = hooks::slot;

constexpr size_t kMaxRecords = 3000;
constexpr UINT kMaxDescriptors = 32;  // par intervalle d'une table
constexpr size_t kMaxConstantBytes = 4096;

struct View {
    char type = 0;  // 's' lecture, 'u' écriture, 'c' constantes
    const void* resource = nullptr;
    int format = 0;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
};

struct Heap {
    UINT64 gpu = 0;
    SIZE_T cpu = 0;
    UINT count = 0;
};

struct Range {
    D3D12_DESCRIPTOR_RANGE_TYPE type;
    UINT base;
    UINT space;
    UINT count;
    UINT offset;
};

struct Parameter {
    D3D12_ROOT_PARAMETER_TYPE type;
    D3D12_SHADER_VISIBILITY visibility;
    UINT base = 0;
    UINT space = 0;
    std::vector<Range> ranges;
};

struct Pipeline {
    UINT64 vs = 0;
    UINT64 ps = 0;
    UINT64 cs = 0;
    bool blend = false;
    bool depth_test = false;
    bool depth_write = false;
    bool stencil = false;
    UINT samples = 1;
};

struct Record {
    std::string head;  // champs fixés au premier dessin, sans le nombre
    unsigned count = 0;
    std::set<UINT64> shaders;
};

std::atomic<bool> g_active{false};
Namer g_namer = nullptr;
UINT g_increment = 0;

std::shared_mutex g_views_mutex;
std::unordered_map<SIZE_T, View> g_views;  // descripteur CPU -> ce qu'il désigne
std::vector<Heap> g_heaps;                 // tas CBV/SRV/UAV visibles par les shaders

std::shared_mutex g_objects_mutex;
std::unordered_map<const void*, Pipeline> g_pipelines;
std::unordered_map<const void*, std::vector<Parameter>> g_signatures;
std::unordered_map<UINT64, std::vector<unsigned char>> g_shaders;

std::mutex g_memory_mutex;
std::map<D3D12_GPU_VIRTUAL_ADDRESS, std::pair<UINT64, D3D12_HEAP_TYPE>> g_buffers;
std::map<D3D12_GPU_VIRTUAL_ADDRESS, std::vector<unsigned char>> g_copies;  // destination -> dernier contenu

std::mutex g_records_mutex;
std::unordered_map<std::string, size_t> g_index;
std::vector<Record> g_records;

std::string text(const char* format, ...) {
    char buffer[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

// Empreinte du code d'un shader ; garde le code une fois. Zéro : pas de shader.
UINT64 keep(const D3D12_SHADER_BYTECODE& code) {
    const auto* bytes = static_cast<const unsigned char*>(code.pShaderBytecode);
    if (!bytes || !code.BytecodeLength) {
        return 0;
    }
    UINT64 hash = 1469598103934665603ull;  // FNV-1a
    for (SIZE_T i = 0; i < code.BytecodeLength; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    auto& stored = g_shaders[hash];
    if (stored.empty()) {
        stored.assign(bytes, bytes + code.BytecodeLength);
    }
    return hash;
}

void set_view(D3D12_CPU_DESCRIPTOR_HANDLE handle, const View& view) {
    const std::unique_lock lock(g_views_mutex);
    g_views[handle.ptr] = view;
}

// ---------------------------------------------------------------- device

using HeapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using CbvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*,
                                       D3D12_CPU_DESCRIPTOR_HANDLE);
using SrvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
                                       D3D12_CPU_DESCRIPTOR_HANDLE);
using UavFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, ID3D12Resource*,
                                       const D3D12_UNORDERED_ACCESS_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CopyFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT,
                                        const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE);
using CopySimpleFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE,
                                              D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);
using ComputeFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);

#define ORIGINAL(type, index) hooks::original_cached<type>(self, index)

HRESULT STDMETHODCALLTYPE heap_hook(ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid,
                                    void** out) {
    const HRESULT result = ORIGINAL(HeapFn, slot::kDeviceCreateDescriptorHeap)(self, desc, riid, out);
    if (SUCCEEDED(result) && desc && out && *out && desc->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV &&
        (desc->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) {
        auto* heap = static_cast<ID3D12DescriptorHeap*>(*out);
        const Heap added{heap->GetGPUDescriptorHandleForHeapStart().ptr,
                         heap->GetCPUDescriptorHandleForHeapStart().ptr, desc->NumDescriptors};
        const std::unique_lock lock(g_views_mutex);
        // Un tas détruit peut avoir laissé sa place à celui-ci.
        std::erase_if(g_heaps, [&](const Heap& old) { return old.gpu == added.gpu; });
        g_heaps.push_back(added);
    }
    return result;
}

void STDMETHODCALLTYPE cbv_hook(ID3D12Device* self, const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc,
                                D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    set_view(handle, View{'c', nullptr, 0, desc ? desc->BufferLocation : 0});
    ORIGINAL(CbvFn, slot::kDeviceCreateConstantBufferView)(self, desc, handle);
}

void STDMETHODCALLTYPE srv_hook(ID3D12Device* self, ID3D12Resource* resource,
                                const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    set_view(handle, View{'s', resource, desc ? static_cast<int>(desc->Format) : 0, 0});
    ORIGINAL(SrvFn, slot::kDeviceCreateShaderResourceView)(self, resource, desc, handle);
    shadow_once::on_srv(self, resource, desc, handle);
}

void STDMETHODCALLTYPE uav_hook(ID3D12Device* self, ID3D12Resource* resource, ID3D12Resource* counter,
                                const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    set_view(handle, View{'u', resource, desc ? static_cast<int>(desc->Format) : 0, 0});
    ORIGINAL(UavFn, slot::kDeviceCreateUnorderedAccessView)(self, resource, counter, desc, handle);
    shadow_once::on_uav(handle);
}

// Sous le verrou des vues.
void copy_view(SIZE_T target, SIZE_T source) {
    const auto found = g_views.find(source);
    if (found == g_views.end()) {
        g_views.erase(target);
    } else {
        const View view = found->second;  // l'insertion peut déplacer la table
        g_views[target] = view;
    }
}

void STDMETHODCALLTYPE copy_hook(ID3D12Device* self, UINT target_ranges, const D3D12_CPU_DESCRIPTOR_HANDLE* targets,
                                 const UINT* target_sizes, UINT source_ranges,
                                 const D3D12_CPU_DESCRIPTOR_HANDLE* sources, const UINT* source_sizes,
                                 D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && targets && sources) {
        const std::unique_lock lock(g_views_mutex);
        UINT s = 0, s_used = 0;
        for (UINT t = 0; t < target_ranges; ++t) {
            const UINT size = target_sizes ? target_sizes[t] : 1;
            for (UINT i = 0; i < size && s < source_ranges; ++i) {
                copy_view(targets[t].ptr + static_cast<SIZE_T>(i) * g_increment,
                          sources[s].ptr + static_cast<SIZE_T>(s_used) * g_increment);
                if (++s_used >= (source_sizes ? source_sizes[s] : 1)) {
                    ++s;
                    s_used = 0;
                }
            }
        }
    }
    ORIGINAL(CopyFn, slot::kDeviceCopyDescriptors)(self, target_ranges, targets, target_sizes, source_ranges, sources,
                                                   source_sizes, type);
}

void STDMETHODCALLTYPE copy_simple_hook(ID3D12Device* self, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE target,
                                        D3D12_CPU_DESCRIPTOR_HANDLE source, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        const std::unique_lock lock(g_views_mutex);
        for (UINT i = 0; i < count; ++i) {
            copy_view(target.ptr + static_cast<SIZE_T>(i) * g_increment,
                      source.ptr + static_cast<SIZE_T>(i) * g_increment);
        }
    }
    ORIGINAL(CopySimpleFn, slot::kDeviceCopyDescriptorsSimple)(self, count, target, source, type);
}

HRESULT STDMETHODCALLTYPE compute_hook(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid,
                                       void** pipeline) {
    const HRESULT result = ORIGINAL(ComputeFn, slot::kDeviceCreateComputePipelineState)(self, desc, riid, pipeline);
    if (SUCCEEDED(result) && desc && pipeline && *pipeline) {
        const std::unique_lock lock(g_objects_mutex);
        Pipeline entry;
        entry.cs = keep(desc->CS);
        g_pipelines[*pipeline] = entry;
    }
    if (SUCCEEDED(result) && desc && pipeline && *pipeline) {
        compute_region::on_pipeline(self, static_cast<ID3D12PipelineState*>(*pipeline), *desc,
                                    ORIGINAL(ComputeFn, slot::kDeviceCreateComputePipelineState));
    }
    return result;
}

// ---------------------------------------------------------------- relevé

const char* visibility_name(D3D12_SHADER_VISIBILITY visibility) {
    switch (visibility) {
        case D3D12_SHADER_VISIBILITY_VERTEX: return "vs";
        case D3D12_SHADER_VISIBILITY_PIXEL: return "ps";
        case D3D12_SHADER_VISIBILITY_ALL: return "all";
        default: return "autre";
    }
}

std::string hex_text(const unsigned char* bytes, size_t size) {
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        constexpr char kHex[] = "0123456789abcdef";
        out += kHex[bytes[i] >> 4];
        out += kHex[bytes[i] & 15];
    }
    return out;
}

// Dernière entrée qui commence à `address` ou avant, ou nul. L'appelant vérifie qu'elle va assez loin.
template <typename Map>
const typename Map::value_type* covering(const Map& map, D3D12_GPU_VIRTUAL_ADDRESS address) {
    auto found = map.upper_bound(address);
    if (found == map.begin()) {
        return nullptr;
    }
    --found;
    return &*found;
}

// Champs JSON d'un tampon de constantes : où il est, et son contenu s'il a pu être connu.
std::string constant_fields(D3D12_GPU_VIRTUAL_ADDRESS address) {
    const char* heap = "inconnu";
    std::vector<unsigned char> copied;
    {
        const std::lock_guard lock(g_memory_mutex);
        if (const auto* buffer = covering(g_buffers, address)) {
            const auto [size, type] = buffer->second;
            if (address - buffer->first < size) {
                heap = type == D3D12_HEAP_TYPE_UPLOAD ? "envoi" : type == D3D12_HEAP_TYPE_DEFAULT ? "carte" : "autre";
            }
        }
        if (const auto* copy = covering(g_copies, address)) {
            const size_t offset = static_cast<size_t>(address - copy->first);
            if (offset < copy->second.size()) {
                copied.assign(copy->second.begin() + offset, copy->second.end());
            }
        }
    }
    std::string from = "lu";
    std::string hex;
    if (!copied.empty()) {
        // La copie vers la carte est ce que le shader lit réellement.
        from = "copie";
        hex = hex_text(copied.data(), copied.size() < kMaxConstantBytes ? copied.size() : kMaxConstantBytes);
    } else {
        unsigned char bytes[kMaxConstantBytes];
        // La zone peut finir avant 4 Kio.
        for (size_t size = kMaxConstantBytes; size >= 256 && hex.empty(); size /= 4) {
            if (constants::read(address, bytes, size)) {
                hex = hex_text(bytes, size);
            }
        }
        if (hex.empty()) {
            from = "illisible";
        }
    }
    return text("\"heap\":\"%s\",\"from\":\"%s\",\"address\":\"%llx\",", heap, from.c_str(), address) +
           "\"hex\":\"" + hex + "\"";
}

struct Collected {
    std::string textures;  // éléments JSON séparés par des virgules
    std::vector<std::pair<std::string, D3D12_GPU_VIRTUAL_ADDRESS>> constants;  // clé JSON sans la valeur
    std::string words;
};

void add(std::string& list, const std::string& element) {
    if (!list.empty()) {
        list += ',';
    }
    list += element;
}

void add_view(Collected& out, const View& view, char type, UINT reg, UINT space, const char* visibility) {
    if (type == 'c') {
        if (view.type == 'c' && view.address) {
            out.constants.emplace_back(text("\"b\":%u,\"space\":%u,\"stage\":\"%s\"", reg, space, visibility),
                                       view.address);
        }
        return;
    }
    if (view.type != type || !view.resource) {
        return;
    }
    const std::string name = g_namer ? g_namer(view.resource) : std::string();
    if (!name.empty()) {
        add(out.textures, text("{\"type\":\"%c\",\"reg\":%u,\"space\":%u,\"stage\":\"%s\",\"format\":%d,", type, reg,
                               space, visibility, view.format) +
                              "\"name\":\"" + name + "\"}");
    }
}

void collect_table(Collected& out, const Parameter& parameter, UINT64 gpu) {
    const std::shared_lock lock(g_views_mutex);
    const Heap* heap = nullptr;
    for (const Heap& candidate : g_heaps) {
        if (gpu >= candidate.gpu && gpu < candidate.gpu + static_cast<UINT64>(candidate.count) * g_increment) {
            heap = &candidate;
        }
    }
    if (!heap) {
        return;
    }
    const UINT first = static_cast<UINT>((gpu - heap->gpu) / g_increment);
    UINT next = 0;
    for (const Range& range : parameter.ranges) {
        if (range.type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER) {
            continue;
        }
        const UINT offset = range.offset == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND ? next : range.offset;
        next = offset + range.count;
        const char type = range.type == D3D12_DESCRIPTOR_RANGE_TYPE_SRV   ? 's'
                          : range.type == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? 'u'
                                                                          : 'c';
        const UINT count = range.count < kMaxDescriptors ? range.count : kMaxDescriptors;
        for (UINT i = 0; i < count && first + offset + i < heap->count; ++i) {
            const auto found = g_views.find(heap->cpu + static_cast<SIZE_T>(first + offset + i) * g_increment);
            if (found != g_views.end()) {
                add_view(out, found->second, type, range.base + i, range.space, visibility_name(parameter.visibility));
            }
        }
    }
}

Collected collect(const void* list, list_state::Bind bind) {
    Collected out;
    const std::shared_lock lock(g_objects_mutex);
    const auto signature = g_signatures.find(list_state::current_signature(list, bind));
    if (signature == g_signatures.end()) {
        return out;
    }
    const std::vector<Parameter>& parameters = signature->second;
    list_state::for_each_root(list, bind, [&](const list_state::Param& bound) {
        if (bound.root >= parameters.size()) {
            return;
        }
        const Parameter& parameter = parameters[bound.root];
        const char* stage = visibility_name(parameter.visibility);
        if (bound.kind == list_state::Kind::Table) {
            collect_table(out, parameter, bound.value);
        } else if (bound.kind == list_state::Kind::Cbv) {
            out.constants.emplace_back(
                text("\"b\":%u,\"space\":%u,\"stage\":\"%s\"", parameter.base, parameter.space, stage), bound.value);
        } else if (bound.kind == list_state::Kind::Constants && bound.words) {
            std::string hex;
            for (UINT i = 0; i < bound.word_count; ++i) {
                const auto* bytes = reinterpret_cast<const unsigned char*>(&bound.words[i]);
                hex += text("%02x%02x%02x%02x", bytes[0], bytes[1], bytes[2], bytes[3]);
            }
            add(out.words, text("{\"b\":%u,\"space\":%u,\"stage\":\"%s\",", parameter.base, parameter.space, stage) +
                               "\"hex\":\"" + hex + "\"}");
        }
    });
    return out;
}

}  // namespace

bool active() { return g_active.load(std::memory_order_relaxed); }

bool skipped(const void* pipeline) {
    static std::atomic<bool> any{false};
    static std::atomic<ULONGLONG> checked{0};
    static std::mutex mutex;
    static std::vector<std::string> prefixes;
    if (!g_active.load(std::memory_order_relaxed) || !pipeline) {
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - checked.load(std::memory_order_relaxed) > 1000) {
        checked.store(now, std::memory_order_relaxed);
        std::vector<std::string> read;
        FILE* file = nullptr;
        if (_wfopen_s(&file, (diag::directory() + L"nier_fsr_p2skip.txt").c_str(), L"rb") == 0 && file) {
            char text[1024] = {};
            const size_t size = std::fread(text, 1, sizeof(text) - 1, file);
            std::fclose(file);
            std::string word;
            for (size_t i = 0; i <= size; ++i) {
                const char c = i < size ? text[i] : ' ';
                if (std::isxdigit(static_cast<unsigned char>(c))) {
                    word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                } else if (!word.empty()) {
                    read.push_back(word);
                    word.clear();
                }
            }
        }
        const std::lock_guard lock(mutex);
        if (read != prefixes) {
            prefixes = read;
            diag::log("P2 : recherche de cause, %zu shader(s) ignoré(s)", prefixes.size());
        }
        any.store(!prefixes.empty(), std::memory_order_relaxed);
    }
    if (!any.load(std::memory_order_relaxed)) {
        return false;
    }
    UINT64 ps = 0, cs = 0;
    {
        const std::shared_lock lock(g_objects_mutex);
        const auto found = g_pipelines.find(pipeline);
        if (found == g_pipelines.end()) {
            return false;
        }
        ps = found->second.ps;
        cs = found->second.cs;
    }
    char text[2][17];
    std::snprintf(text[0], sizeof(text[0]), "%016llx", static_cast<unsigned long long>(ps));
    std::snprintf(text[1], sizeof(text[1]), "%016llx", static_cast<unsigned long long>(cs));
    const std::lock_guard lock(mutex);
    for (const std::string& prefix : prefixes) {
        if ((ps && std::strncmp(text[0], prefix.c_str(), prefix.size()) == 0) ||
            (cs && std::strncmp(text[1], prefix.c_str(), prefix.size()) == 0)) {
            return true;
        }
    }
    return false;
}

std::string label(const void* pipeline) {
    UINT64 ps = 0, cs = 0;
    bool blend = false, depth_test = false, depth_write = false;
    {
        const std::shared_lock lock(g_objects_mutex);
        const auto found = g_pipelines.find(pipeline);
        if (found == g_pipelines.end()) {
            return {};
        }
        ps = found->second.ps;
        cs = found->second.cs;
        blend = found->second.blend;
        depth_test = found->second.depth_test;
        depth_write = found->second.depth_write;
    }
    char text[48];
    if (cs) {
        std::snprintf(text, sizeof(text), "cs %08llx", static_cast<unsigned long long>(cs >> 32));
    } else {
        // État du pipeline, pour ranger les passes (temps par passe) : écrit la profondeur (géométrie opaque),
        // la teste seulement, mélange les couleurs (transparents, lumières additionnées).
        std::snprintf(text, sizeof(text), "ps %08llx [%s%s%s]", static_cast<unsigned long long>(ps >> 32),
                      depth_write ? "écrit-z " : depth_test ? "teste-z " : "", blend ? "mélange" : "opaque",
                      "");
    }
    return text;
}

void install(ID3D12Device* device, Namer namer, bool forced) {
    if (!forced && GetFileAttributesW((diag::directory() + L"nier_fsr_inventory.flag").c_str()) ==
                       INVALID_FILE_ATTRIBUTES) {
        return;
    }
    g_namer = namer;
    g_increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto patch = [device](unsigned index, auto* detour) {
        hooks::patch_vtable(device, index, reinterpret_cast<void*>(detour));
    };
    patch(slot::kDeviceCreateDescriptorHeap, &heap_hook);
    patch(slot::kDeviceCreateConstantBufferView, &cbv_hook);
    patch(slot::kDeviceCreateShaderResourceView, &srv_hook);
    patch(slot::kDeviceCreateUnorderedAccessView, &uav_hook);
    patch(slot::kDeviceCopyDescriptors, &copy_hook);
    patch(slot::kDeviceCopyDescriptorsSimple, &copy_simple_hook);
    patch(slot::kDeviceCreateComputePipelineState, &compute_hook);
    g_active = true;
    diag::log("inventaire des passes : actif");
}

void on_graphics_pipeline(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    if (!active()) {
        return;
    }
    const std::unique_lock lock(g_objects_mutex);
    Pipeline entry;
    entry.vs = keep(desc.VS);
    entry.ps = keep(desc.PS);
    entry.blend = desc.BlendState.RenderTarget[0].BlendEnable != FALSE;
    entry.depth_test = desc.DepthStencilState.DepthEnable != FALSE;
    entry.depth_write = entry.depth_test && desc.DepthStencilState.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ZERO;
    entry.stencil = desc.DepthStencilState.StencilEnable != FALSE;
    entry.samples = desc.SampleDesc.Count;
    g_pipelines[pipeline] = entry;
}

void on_root_signature(const void* signature, const void* data, size_t size) {
    if (!active() || !signature || !data) {
        return;
    }
    ID3D12VersionedRootSignatureDeserializer* reader = nullptr;
    if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(data, size, IID_PPV_ARGS(&reader)))) {
        return;
    }
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc = nullptr;
    if (SUCCEEDED(reader->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_0, &desc))) {
        std::vector<Parameter> parameters;
        for (UINT i = 0; i < desc->Desc_1_0.NumParameters; ++i) {
            const D3D12_ROOT_PARAMETER& source = desc->Desc_1_0.pParameters[i];
            Parameter parameter{source.ParameterType, source.ShaderVisibility};
            if (source.ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) {
                for (UINT r = 0; r < source.DescriptorTable.NumDescriptorRanges; ++r) {
                    const D3D12_DESCRIPTOR_RANGE& range = source.DescriptorTable.pDescriptorRanges[r];
                    parameter.ranges.push_back({range.RangeType, range.BaseShaderRegister, range.RegisterSpace,
                                                range.NumDescriptors, range.OffsetInDescriptorsFromTableStart});
                }
            } else if (source.ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS) {
                parameter.base = source.Constants.ShaderRegister;
                parameter.space = source.Constants.RegisterSpace;
            } else {
                parameter.base = source.Descriptor.ShaderRegister;
                parameter.space = source.Descriptor.RegisterSpace;
            }
            parameters.push_back(std::move(parameter));
        }
        const std::unique_lock lock(g_objects_mutex);
        g_signatures[signature] = std::move(parameters);
    }
    reader->Release();
}

void on_buffer(D3D12_GPU_VIRTUAL_ADDRESS address, UINT64 size, D3D12_HEAP_TYPE heap) {
    if (!active()) {
        return;
    }
    const std::lock_guard lock(g_memory_mutex);
    // Un nouveau tampon remplace ceux qu'il recouvre, et ce qu'on y avait copié.
    const auto drop = [&](auto& map, auto length) {
        auto first = map.lower_bound(address);
        if (first != map.begin()) {
            const auto before = std::prev(first);
            if (before->first + length(before->second) > address) {
                first = before;
            }
        }
        map.erase(first, map.lower_bound(address + size));
    };
    drop(g_buffers, [](const auto& entry) { return entry.first; });
    drop(g_copies, [](const auto& entry) { return entry.size(); });
    g_buffers[address] = {size, heap};
}

void on_copy(D3D12_GPU_VIRTUAL_ADDRESS target, D3D12_GPU_VIRTUAL_ADDRESS source, UINT64 size) {
    // Seules les petites copies peuvent être des constantes.
    if (!active() || size == 0 || size > kMaxConstantBytes) {
        return;
    }
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    if (!constants::read(source, bytes.data(), bytes.size())) {
        return;
    }
    const std::lock_guard lock(g_memory_mutex);
    g_copies[target] = std::move(bytes);
}

void begin() {
    const std::lock_guard lock(g_records_mutex);
    g_index.clear();
    g_records.clear();
}

void draw(const void* list, const Pass& pass, bool compute) {
    if (!active()) {
        return;
    }
    const ID3D12PipelineState* pipeline = list_state::current_pipeline(list);
    Pipeline state;
    bool known = false;
    {
        const std::shared_lock lock(g_objects_mutex);
        const auto found = g_pipelines.find(pipeline);
        known = found != g_pipelines.end();
        if (known) {
            state = found->second;
        }
    }
    const Collected bound = collect(list, compute ? list_state::kCompute : list_state::kGraphics);

    char buffer[1024];
    std::snprintf(buffer, sizeof(buffer),
                  "{\"list\":\"%p\",\"kind\":\"%s\",\"targets\":\"%s\",\"depth\":\"%s\","
                  "\"viewport\":[%.2f,%.2f,%.2f,%.2f],\"scissor\":[%ld,%ld,%ld,%ld],"
                  "\"known\":%d,\"vs\":\"%016llx\",\"ps\":\"%016llx\",\"cs\":\"%016llx\",\"blend\":%d,"
                  "\"depth_test\":%d,\"depth_write\":%d,\"stencil\":%d,\"samples\":%u",
                  list, compute ? "dispatch" : "draw", compute ? "" : pass.targets.c_str(),
                  compute ? "" : pass.depth.c_str(), pass.viewport.TopLeftX, pass.viewport.TopLeftY,
                  pass.viewport.Width, pass.viewport.Height, pass.scissor.left, pass.scissor.top, pass.scissor.right,
                  pass.scissor.bottom, known ? 1 : 0, state.vs, state.ps, state.cs, state.blend, state.depth_test,
                  state.depth_write, state.stencil, state.samples);
    const std::string key = std::string(buffer) + "|" + bound.textures;

    const std::lock_guard lock(g_records_mutex);
    const auto found = g_index.find(key);
    if (found != g_index.end()) {
        ++g_records[found->second].count;
        return;
    }
    if (g_records.size() >= kMaxRecords) {
        return;
    }
    // Les constantes ne sont lues qu'au premier dessin de la passe : la lecture est lente.
    std::string constants_json;
    for (const auto& [head, address] : bound.constants) {
        add(constants_json, "{" + head + "," + constant_fields(address) + "}");
    }
    Record record;
    record.head = std::string(buffer) + ",\"textures\":[" + bound.textures + "],\"constants\":[" + constants_json +
                  "],\"words\":[" + bound.words + "]";
    record.count = 1;
    record.shaders = {state.vs, state.ps, state.cs};
    g_index.emplace(key, g_records.size());
    g_records.push_back(std::move(record));
}

void write(const std::wstring& directory, int index) {
    if (!active()) {
        return;
    }
    const std::lock_guard lock(g_records_mutex);
    const std::wstring shaders = directory + L"nier_fsr_shaders\\";
    CreateDirectoryW(shaders.c_str(), nullptr);
    FILE* file = nullptr;
    const std::wstring path = directory + L"nier_fsr_passes_" + std::to_wstring(index) + L".jsonl";
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file) {
        diag::log("inventaire : impossible d'écrire le relevé");
        return;
    }
    std::set<UINT64> used;
    unsigned unknown = 0;
    for (const Record& record : g_records) {
        std::fprintf(file, "%s,\"count\":%u}\n", record.head.c_str(), record.count);
        used.insert(record.shaders.begin(), record.shaders.end());
        unknown += record.head.find("\"known\":0") != std::string::npos ? 1 : 0;
    }
    std::fclose(file);
    {
        const std::shared_lock objects(g_objects_mutex);
        for (const UINT64 hash : used) {
            const auto found = g_shaders.find(hash);
            wchar_t name[32];
            swprintf_s(name, L"%016llx.cso", hash);
            FILE* out = nullptr;
            if (found != g_shaders.end() && _wfopen_s(&out, (shaders + name).c_str(), L"wb") == 0 && out) {
                std::fwrite(found->second.data(), 1, found->second.size(), out);
                std::fclose(out);
            }
        }
    }
    diag::log("inventaire %d : %zu passes écrites, %u avec un pipeline inconnu", index, g_records.size(), unknown);
}

}  // namespace capture::inventory
