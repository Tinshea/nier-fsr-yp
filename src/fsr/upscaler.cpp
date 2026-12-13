#include "fsr/upscaler.h"

#include <atomic>
#include <algorithm>
#include <windows.h>

#include <d3dcompiler.h>

#include <dx12/ffx_api_dx12.h>
#include <ffx_api_loader.h>
#include <ffx_upscale.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "diag/log.h"

namespace fsr {
namespace {

// Dernière recopie de l'image de FSR dans la scène (relevés : copie vers le disque).
std::atomic<const void*> g_upscaled_list{nullptr};
std::atomic<ID3D12Resource*> g_upscaled_color{nullptr};
std::atomic<D3D12_RESOURCE_STATES> g_upscaled_state{D3D12_RESOURCE_STATE_COMMON};

// Recopie la profondeur en flottant et calcule d'où venait chaque pixel (mouvement de la caméra seul).
constexpr char kShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float4x4 reprojection;
    float2 size;
    float2 jitter;
    uint moving;
    float2 vel_extent;  // P4 : taille, en texels, de la zone de la cible de vitesse qui couvre la zone de rendu
    uint use_velocity;
    float vel_scale;    // P4 : durée de l'image / 1/60 s (la vitesse du jeu vaut pour un pas de 60 Hz)
    float2 source;      // zone lue dans la profondeur ; égale à size, sauf préparation réduite (Inputs::coarse)
};
Texture2D<float> depth_in : register(t0);
Texture2D<float4> velocity_in : register(t1);
RWTexture2D<float> depth_out : register(u0);
RWTexture2D<float2> motion_out : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) {
        return;
    }
    const uint2 from = min(uint2((float2(id.xy) + 0.5) * (source / size)), uint2(source) - 1);
    const float2 uv = (float2(from) + 0.5 - jitter) / source;
    const float z = depth_in[from];
    depth_out[id.xy] = z;
    float2 motion = 0;
    if (moving) {
        // Le pixel jittéré montre le point qui, sans jitter, tomberait en (centre - jitter).
        const float4 before = mul(reprojection, float4(uv.x * 2 - 1, 1 - uv.y * 2, z, 1));
        if (before.w > 1e-6) {
            motion = (float2(before.x, -before.y) / before.w * 0.5 + 0.5 - uv) * size;  // en pixels
        }
    }
    if (use_velocity) {
        // Vitesse des objets du jeu (RGBA8, neutre à 128) : position courante moins précédente, en NDC, multipliée
        // par 10 puis codée 0,5 + 2 x. FSR veut l'inverse (précédente moins courante), en pixels, y vers le bas.
        // La vitesse de la caméra n'est pas dans cette cible (shader neutralisé) : un pixel non neutre est un objet.
        const uint2 extent = uint2(vel_extent);
        const uint2 texel = min(uint2(max(uv, 0) * vel_extent), extent - 1);
        const float2 delta = velocity_in[texel].xy * 255.0 - 128.0;
        if (any(abs(delta) > 1.0)) {
            const float2 ndc = delta / 255.0 / 20.0 * vel_scale;
            motion = float2(-ndc.x * size.x * 0.5, ndc.y * size.y * 0.5);
        }
    }
    motion_out[id.xy] = motion;
}
)";

constexpr UINT kConstants = 27;
constexpr int kMaxMessages = 20;

struct Constants {
    float reprojection[16];
    float size[2];
    float jitter[2];
    UINT moving;
    float vel_extent[2];
    UINT use_velocity;
    float vel_scale;
    float source[2];
};
static_assert(sizeof(Constants) == kConstants * sizeof(UINT));

// Tout ce qui dépend de la taille de la scène.
struct Sized {
    UINT width = 0;
    UINT height = 0;
    UINT out_width = 0;  // égal à width en Native AA
    UINT out_height = 0;
    int major = 0;  // version demandée à la création
    ffxContext context = nullptr;
    ID3D12Resource* depth_copy = nullptr;  // R24G8, au repos en COPY_DEST
    ID3D12Resource* depth = nullptr;       // R32F, au repos en lecture
    ID3D12Resource* motion = nullptr;      // RG16F, au repos en lecture
    ID3D12Resource* output = nullptr;      // au repos en UAV ; Native AA seulement
    ID3D12Resource* reactive = nullptr;    // R8_UNORM, masque réactif (P3), au repos en UAV
    ID3D12DescriptorHeap* heap = nullptr;
    ID3D12Resource* velocity_view = nullptr;  // P4 : cible de vitesse du jeu lue par la case 1 du tas
};

std::mutex g_mutex;
std::wstring g_library;
int g_major = 4;
ffxFunctions g_ffx{};
bool g_failed = false;
bool g_reactive_refused = false;  // P3 : cette version de FSR refuse la génération du masque
ID3D12Device* g_device = nullptr;
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState* g_pipeline = nullptr;
Sized g_current;
Sized g_retired;  // gardé jusqu'au changement suivant : des command lists peuvent encore s'y référer

// Ce que prepare() laisse à upscale().
struct Pending {
    bool ready = false;
    float jitter_x = 0;
    float jitter_y = 0;
    camera::Motion camera;
    float frame_ms = 0;
    bool reset = false;
    bool timed = false;
    UINT slot = 0;
};
Pending g_pending;
std::atomic<float> g_sharpness{0.5f};
bool g_upscaling = true;  // dernier passage : avec FSR, ou préparation seule (mesures à ne pas mélanger)
bool g_split[8]{};  // mesure faite en deux temps : le reste de l'image est entre les deux
int g_messages = 0;
bool g_debug_refused = false;  // vue de débogage, par le dernier contexte créé

constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

// Durée de notre passage, mesurée par la carte graphique. Un emplacement est relu quand il revient,
// plusieurs images plus tard.
constexpr UINT kTimings = 8;
constexpr UINT kStamps = 4;  // début, après la préparation, après FSR, fin
constexpr UINT kReport = 1500;
ID3D12QueryHeap* g_queries = nullptr;
ID3D12Resource* g_times = nullptr;
UINT64 g_frequency = 0;
UINT64 g_count = 0;
Cost g_sum;  // sommes, pas encore divisées
Totals g_totals;  // jamais remis à zéro
double g_worst = 0;

template <typename T>
void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

void release(Sized& sized) {
    if (sized.context) {
        g_ffx.DestroyContext(&sized.context, nullptr);
    }
    release(sized.depth_copy);
    release(sized.depth);
    release(sized.motion);
    release(sized.output);
    release(sized.reactive);
    release(sized.heap);
    sized = Sized{};
}

bool fail(const char* step, unsigned long code) {
    diag::log("FSR désactivé : %s (0x%08lX)", step, code);
    g_failed = true;
    return false;
}

void ffx_message(uint32_t type, const wchar_t* message) {
    if (g_messages < kMaxMessages && message) {
        ++g_messages;
        char utf8[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, message, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
        diag::log("FSR %s : %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "erreur" : "avertissement", utf8);
    }
}

bool create_shared() {
    if (g_pipeline) {
        return true;
    }
    const HMODULE module = LoadLibraryExW(g_library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (module == nullptr) {
        return fail("amd_fidelityfx_dx12.dll introuvable", GetLastError());
    }
    ffxLoadFunctions(&g_ffx, module);
    if (!g_ffx.CreateContext || !g_ffx.DestroyContext || !g_ffx.Dispatch) {
        return fail("fonctions FidelityFX absentes", 0);
    }

    D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0},
                                        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 2}};
    D3D12_ROOT_PARAMETER parameters[2] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, kConstants};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {2, ranges};
    const D3D12_ROOT_SIGNATURE_DESC root{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob* blob = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT result = D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(result)) {
        result = g_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g_root));
    }
    release(blob);
    if (SUCCEEDED(result)) {
        result = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob,
                            &errors);
        if (FAILED(result) && errors) {
            diag::log("shader : %s", static_cast<const char*>(errors->GetBufferPointer()));
        }
    }
    if (SUCCEEDED(result)) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = g_root;
        desc.CS = {blob->GetBufferPointer(), blob->GetBufferSize()};
        result = g_device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&g_pipeline));
    }
    release(blob);
    release(errors);
    return SUCCEEDED(result) || fail("préparation des mouvements", static_cast<unsigned long>(result));
}

ID3D12Resource* create_texture(UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                               D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ID3D12Resource* resource = nullptr;
    g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource));
    return resource;
}

// Identifiant de la version voulue parmi celles que propose la bibliothèque ; 0 si elle n'y est pas.
uint64_t find_version(int major, const char*& name) {
    if (!g_ffx.Query) {
        return 0;
    }
    uint64_t ids[16]{};
    const char* names[16]{};
    uint64_t count = 16;
    ffxQueryDescGetVersions query{};
    query.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    query.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    query.device = g_device;
    query.outputCount = &count;
    query.versionIds = ids;
    query.versionNames = names;
    if (g_ffx.Query(nullptr, &query.header) != FFX_API_RETURN_OK) {
        return 0;
    }
    for (uint64_t i = 0; i < count && i < 16; ++i) {
        if (names[i] && std::atoi(names[i]) == major) {
            name = names[i];
            return ids[i];
        }
    }
    return 0;
}

// `output_format` inconnu : agrandissement, la sortie appartient à l'appelant et l'entrée est l'image finale
// (couleurs déjà corrigées pour l'écran) et non la scène HDR.
// `upscale` faux : seulement les textures de préparation, sans contexte FSR (un contexte déjà là est gardé).
bool create_sized(Sized& current, Sized& retired, UINT width, UINT height, UINT out_width, UINT out_height,
                  DXGI_FORMAT output_format, bool upscale) {
    if (current.width == width && current.height == height && current.out_width == out_width &&
        current.out_height == out_height && (!upscale || (current.context && current.major == g_major))) {
        return true;
    }
    release(retired);
    retired = current;
    current = Sized{};
    const bool native = upscale && output_format != DXGI_FORMAT_UNKNOWN;
    Sized sized;
    sized.width = width;
    sized.height = height;
    sized.out_width = out_width;
    sized.out_height = out_height;
    sized.major = g_major;

    constexpr auto kUav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    sized.depth_copy = create_texture(width, height, DXGI_FORMAT_R24G8_TYPELESS, D3D12_RESOURCE_FLAG_NONE,
                                      D3D12_RESOURCE_STATE_COPY_DEST);
    sized.depth = create_texture(width, height, DXGI_FORMAT_R32_FLOAT, kUav, kRead);
    sized.motion = create_texture(width, height, DXGI_FORMAT_R16G16_FLOAT, kUav, kRead);
    if (native) {
        sized.output = create_texture(width, height, output_format, kUav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    // Facultatif : sans lui, FSR tourne sans masque réactif.
    if (upscale) {
        sized.reactive =
            create_texture(width, height, DXGI_FORMAT_R8_UNORM, kUav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4,
                                          D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&sized.heap));
    if (!sized.depth_copy || !sized.depth || !sized.motion || (native && !sized.output) || !sized.heap) {
        release(sized);
        return fail("textures de travail", 0);
    }

    const UINT step = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE handle = sized.heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    g_device->CreateShaderResourceView(sized.depth_copy, &srv, handle);
    handle.ptr += step;
    // Case 1 : la cible de vitesse du jeu (P4), vide tant qu'elle n'est pas lue.
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    g_device->CreateShaderResourceView(nullptr, &srv, handle);
    handle.ptr += step;
    g_device->CreateUnorderedAccessView(sized.depth, nullptr, nullptr, handle);
    handle.ptr += step;
    g_device->CreateUnorderedAccessView(sized.motion, nullptr, nullptr, handle);
    if (!upscale) {
        current = sized;
        diag::log("préparation sans FSR : textures %ux%u (génération d'images seule)", width, height);
        return true;
    }

    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = g_device;
    ffxCreateContextDescUpscale create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    create.header.pNext = &backend.header;
    create.flags = native ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE
                          : FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
    create.maxRenderSize = {width, height};
    create.maxUpscaleSize = {out_width, out_height};
    create.fpMessage = &ffx_message;
    // Vérificateur d'AMD, tant que nier_fsr_debugcheck.flag existe. FSR 4 refuse ensuite de tourner : 3.1 seulement.
    if (g_major < 4 &&
        GetFileAttributesW((diag::directory() + L"nier_fsr_debugcheck.flag").c_str()) != INVALID_FILE_ATTRIBUTES) {
        create.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
    }
    const char* version = "par défaut";
    ffxOverrideVersion override{};
    override.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    override.versionId = find_version(g_major, version);
    if (override.versionId) {
        backend.header.pNext = &override.header;
    } else {
        diag::log("FSR %d indisponible : version par défaut de la bibliothèque", g_major);
    }
    const ffxReturnCode_t code = g_ffx.CreateContext(&sized.context, &create.header, nullptr);
    if (code != FFX_API_RETURN_OK) {
        sized.context = nullptr;
        release(sized);
        return fail("création du contexte FSR", code);
    }
    current = sized;
    if (g_ffx.Query) {
        FfxApiEffectMemoryUsage usage{};
        ffxQueryDescUpscaleGetGPUMemoryUsage memory{};
        memory.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE;
        memory.gpuMemoryUsageUpscaler = &usage;
        if (g_ffx.Query(&current.context, &memory.header) == FFX_API_RETURN_OK) {
            diag::log("FSR : mémoire vidéo du contexte %.1f Mo (dont %.1f Mo partageables)",
                      usage.totalUsageInBytes / 1048576.0, usage.aliasableUsageInBytes / 1048576.0);
        }
    }
    g_debug_refused = false;
    g_reactive_refused = false;
    if ((create.flags & FFX_UPSCALE_ENABLE_DEBUG_CHECKING) != 0) {
        diag::log("FSR : vérificateur AMD activé");
    }
    if (native) {
        // « native » veut dire : FSR est enregistré dans la liste du jeu sur la scène HDR, sortie dans une texture du plugin.
        // Ce n'est pas le mode Native AA (ratio 1) : la taille de rendu max est celle des cibles du jeu, la zone réellement
        // rendue vient du mode choisi (région réduite).
        diag::log("FSR : contexte créé dans la liste du jeu, rendu max %ux%u, version %s", width, height, version);
    } else {
        diag::log("FSR : contexte créé de %ux%u vers %ux%u (agrandissement), version %s", width, height, out_width,
                  out_height, version);
    }
    // Les mesures d'une version ne se mélangent pas avec celles d'une autre.
    g_sum = Cost{};
    g_worst = 0;
    return true;
}

void create_timer() {
    const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kTimings * kStamps, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kTimings * kStamps * sizeof(UINT64);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(g_device->CreateQueryHeap(&queries, IID_PPV_ARGS(&g_queries))) ||
        FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&g_times)))) {
        release(g_queries);
    }
}

Cost average(const Cost& sum) {
    Cost result = sum;
    if (sum.samples) {
        result.prepare /= sum.samples;
        result.fsr /= sum.samples;
        result.copy /= sum.samples;
    }
    return result;
}

void read_timing(UINT slot) {
    const D3D12_RANGE range{slot * kStamps * sizeof(UINT64), (slot + 1) * kStamps * sizeof(UINT64)};
    void* data = nullptr;
    if (FAILED(g_times->Map(0, &range, &data))) {
        return;
    }
    UINT64 times[kStamps];
    std::memcpy(times, static_cast<const UINT64*>(data) + slot * kStamps, sizeof(times));
    const D3D12_RANGE nothing{0, 0};
    g_times->Unmap(0, &nothing);
    for (UINT i = 1; i < kStamps; ++i) {
        if (times[i] < times[i - 1]) {
            return;
        }
    }
    const double scale = 1000.0 / static_cast<double>(g_frequency);
    const double total = g_split[slot]
                             ? static_cast<double>((times[1] - times[0]) + (times[3] - times[2])) * scale
                             : static_cast<double>(times[3] - times[0]) * scale;
    if (total <= 0 || total > 100) {
        return;
    }
    if (g_split[slot]) {
        // Agrandissement : préparation, puis FSR beaucoup plus loin dans l'image.
        g_sum.prepare += static_cast<double>(times[1] - times[0]) * scale;
        g_sum.fsr += static_cast<double>(times[3] - times[2]) * scale;
    } else {
        g_sum.prepare += static_cast<double>(times[1] - times[0]) * scale;
        g_sum.fsr += static_cast<double>(times[2] - times[1]) * scale;
        g_sum.copy += static_cast<double>(times[3] - times[2]) * scale;
    }
    g_worst = total > g_worst ? total : g_worst;
    g_totals.ms += total;
    ++g_totals.samples;
    if (++g_sum.samples >= kReport) {
        const Cost cost = average(g_sum);
        if (g_upscaling) {
            diag::log("FSR : coût %.2f ms en moyenne (préparation %.2f, FSR %.2f, recopie %.2f), %.2f ms au pire",
                      cost.total(), cost.prepare, cost.fsr, cost.copy, g_worst);
        } else {
            diag::log("préparation sans FSR : %.2f ms en moyenne, %.2f ms au pire", cost.total(), g_worst);
        }
        g_sum = Cost{};
        g_worst = 0;
    }
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after,
                                  UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = subresource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

void (*g_prepared_callback)(const Prepared&) = nullptr;

// P3 : copie de la scène avant les transparents, et masque réactif généré d'après elle.
ID3D12Resource* g_opaque = nullptr;  // même taille et format que la scène, au repos en COPY_DEST
ID3D12Resource* g_opaque_retired = nullptr;
UINT64 g_opaque_width = 0;
UINT g_opaque_height = 0;
UINT g_opaque_region_width = 0;
UINT g_opaque_region_height = 0;
bool g_opaque_ready = false;
unsigned g_reactive_count = 0;
bool g_reactive_made = false;  // le dernier lancement a généré un masque

// Vue de débogage d'AMD, dessinée par FSR sur son résultat.
diag::Flag g_debug_view{L"nier_fsr_upscale_debug.flag"};

// Lance FSR, avec la vue de débogage si elle est demandée. FSR 4 la refuse : on relance alors sans elle,
// pour ne pas couper FSR à cause d'un diagnostic.
ffxReturnCode_t run_upscale(ffxContext& context, ffxDispatchDescUpscale& desc) {
    if (g_debug_view.read() && !g_debug_refused) {
        desc.flags |= FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW;
    }
    ffxReturnCode_t code = g_ffx.Dispatch(&context, &desc.header);
    if (code != FFX_API_RETURN_OK && (desc.flags & FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW)) {
        g_debug_refused = true;
        diag::log("FSR : vue de débogage refusée par cette version (0x%08X)", code);
        desc.flags &= ~static_cast<uint32_t>(FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW);
        code = g_ffx.Dispatch(&context, &desc.header);
    }
    return code;
}

// P3 : masque réactif d'après la copie de la scène avant les transparents (g_opaque) et la scène complète
// (in.color, déjà en lecture). Vrai : le masque est prêt, en lecture.
bool generate_reactive(const Inputs& in) {
    D3D12_RESOURCE_BARRIER barrier = transition(g_opaque, D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    in.list->ResourceBarrier(1, &barrier);
    ffxDispatchDescUpscaleGenerateReactiveMask generate{};
    generate.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE_GENERATEREACTIVEMASK;
    generate.commandList = in.list;
    generate.colorOpaqueOnly = ffxApiGetResourceDX12(g_opaque, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    generate.colorPreUpscale = ffxApiGetResourceDX12(in.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    generate.outReactive = ffxApiGetResourceDX12(g_current.reactive, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    generate.renderSize = {g_opaque_region_width, g_opaque_region_height};
    // Valeurs de l'exemple d'AMD.
    generate.scale = 1.0f;
    generate.cutoffThreshold = 0.2f;
    generate.binaryValue = 0.9f;
    generate.flags = FFX_UPSCALE_AUTOREACTIVEFLAGS_APPLY_TONEMAP | FFX_UPSCALE_AUTOREACTIVEFLAGS_APPLY_THRESHOLD |
                     FFX_UPSCALE_AUTOREACTIVEFLAGS_USE_COMPONENTS_MAX;
    const ffxReturnCode_t code = g_ffx.Dispatch(&g_current.context, &generate.header);
    barrier = transition(g_opaque, kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    in.list->ResourceBarrier(1, &barrier);
    if (code != FFX_API_RETURN_OK) {
        g_reactive_refused = true;
        diag::log("P3 : masque réactif refusé par cette version de FSR (0x%08X) : FSR continue sans lui", code);
        return false;
    }
    barrier = transition(g_current.reactive, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);
    in.list->ResourceBarrier(1, &barrier);
    ++g_reactive_count;
    g_reactive_made = true;
    return true;
}

void prepare_inputs(const Inputs& in, Sized& sized) {
    ID3D12GraphicsCommandList* list = in.list;
    // Plan 0 (profondeur) seul : le stencil ne sert pas.
    D3D12_RESOURCE_BARRIER barrier = transition(in.depth, in.depth_state, D3D12_RESOURCE_STATE_COPY_SOURCE, 0);
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = sized.depth_copy;
    target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION source = target;
    source.pResource = in.depth;
    list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    barrier = transition(in.depth, D3D12_RESOURCE_STATE_COPY_SOURCE, in.depth_state, 0);
    list->ResourceBarrier(1, &barrier);

    constexpr auto kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_BARRIER before[] = {
        transition(sized.depth_copy, D3D12_RESOURCE_STATE_COPY_DEST, kRead, 0),
        transition(sized.depth, kRead, kUav),
        transition(sized.motion, kRead, kUav),
    };
    list->ResourceBarrier(3, before);

    // P4 : la cible de vitesse du jeu, lisible pour ce calcul le temps de l'appel.
    const bool velocity = in.velocity != nullptr;
    const bool velocity_barrier = velocity && !(in.velocity_state & kRead);
    if (velocity) {
        if (sized.velocity_view != in.velocity) {
            const D3D12_RESOURCE_DESC desc = in.velocity->GetDesc();
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : desc.Format;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D.MipLevels = 1;
            D3D12_CPU_DESCRIPTOR_HANDLE slot_1 = sized.heap->GetCPUDescriptorHandleForHeapStart();
            slot_1.ptr += g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            g_device->CreateShaderResourceView(in.velocity, &view, slot_1);
            sized.velocity_view = in.velocity;
            diag::log("P4 : cible de vitesse du jeu lue par FSR (%llux%u, format %d)", static_cast<unsigned long long>(desc.Width), desc.Height, static_cast<int>(desc.Format));
        }
        if (velocity_barrier) {
            const D3D12_RESOURCE_BARRIER to_read = transition(in.velocity, in.velocity_state, kRead);
            list->ResourceBarrier(1, &to_read);
        }
    }

    Constants constants{};
    if (in.camera.continuous) {
        std::memcpy(constants.reprojection, in.camera.reprojection, sizeof(constants.reprojection));
    }
    const UINT source_width = in.render_width ? in.render_width : sized.width;
    const UINT source_height = in.render_height ? in.render_height : sized.height;
    const auto reduced = [&](UINT side) {
        return in.coarse > 1 ? (std::max)(1u, static_cast<UINT>(std::lround(static_cast<float>(side) / in.coarse))) : side;
    };
    const UINT render_width = reduced(source_width), render_height = reduced(source_height);
    constants.source[0] = static_cast<float>(source_width);
    constants.source[1] = static_cast<float>(source_height);
    constants.size[0] = static_cast<float>(render_width);
    constants.size[1] = static_cast<float>(render_height);
    constants.jitter[0] = in.jitter_x;
    constants.jitter[1] = in.jitter_y;
    constants.moving = in.camera.continuous ? 1 : 0;
    if (velocity) {
        // La cible de vitesse suit la zone de rendu comme la scène (zone réduite, P2).
        const D3D12_RESOURCE_DESC desc = in.velocity->GetDesc();
        constants.vel_extent[0] = static_cast<float>(desc.Width) * static_cast<float>(source_width) / static_cast<float>(sized.width);
        constants.vel_extent[1] = static_cast<float>(desc.Height) * static_cast<float>(source_height) / static_cast<float>(sized.height);
        constants.use_velocity = 1;
        // Calibration P4 (notes/rendu.md) : le déplacement décodé est 2 à 4 fois plus grand que celui mesuré entre deux
        // images à environ 150 images par seconde, soit le rapport 6,7 ms / 16,7 ms. La vitesse du jeu est donc ramenée à
        // la durée de l'image. Hypothèse étayée par cette seule mesure, pas encore vérifiée en jeu.
        constants.vel_scale = std::clamp(in.frame_ms / (1000.0f / 60.0f), 0.05f, 1.0f);
    }
    ID3D12DescriptorHeap* heap = sized.heap;
    list->SetDescriptorHeaps(1, &heap);
    list->SetComputeRootSignature(g_root);
    list->SetPipelineState(g_pipeline);
    list->SetComputeRoot32BitConstants(0, kConstants, &constants, 0);
    list->SetComputeRootDescriptorTable(1, heap->GetGPUDescriptorHandleForHeapStart());
    list->Dispatch((render_width + 7) / 8, (render_height + 7) / 8, 1);

    const D3D12_RESOURCE_BARRIER after[] = {
        transition(sized.depth_copy, kRead, D3D12_RESOURCE_STATE_COPY_DEST, 0),
        transition(sized.depth, kUav, kRead),
        transition(sized.motion, kUav, kRead),
    };
    list->ResourceBarrier(3, after);
    if (velocity_barrier) {
        const D3D12_RESOURCE_BARRIER back = transition(in.velocity, kRead, in.velocity_state);
        list->ResourceBarrier(1, &back);
    }
    if (g_prepared_callback) {
        g_prepared_callback({list, sized.depth, sized.motion, render_width, render_height, in.jitter_x, in.jitter_y,
                             in.camera, in.frame_ms, in.reset});
    }
}

}  // namespace

void set_prepared_callback(void (*callback)(const Prepared&)) { g_prepared_callback = callback; }

namespace {
bool record(const Inputs& in, bool upscale);
}

void set_library(const std::wstring& path) {
    const std::lock_guard lock(g_mutex);
    g_library = path;
}

bool dispatch(const Inputs& in) {
    const std::lock_guard lock(g_mutex);
    Inputs full = in;
    full.coarse = 1;  // FSR lit la scène et la profondeur à la même taille
    return record(full, true);
}

bool prepare_only(const Inputs& in) {
    const std::lock_guard lock(g_mutex);
    return record(in, false);
}

namespace {

// Sous g_mutex.
bool record(const Inputs& in, bool upscale) {
    if (g_failed || !in.list || !in.color || !in.depth) {
        return false;
    }
    if (g_device == nullptr && FAILED(in.list->GetDevice(IID_PPV_ARGS(&g_device)))) {
        return false;
    }
    const D3D12_RESOURCE_DESC color = in.color->GetDesc();
    const D3D12_RESOURCE_DESC depth = in.depth->GetDesc();
    if (depth.SampleDesc.Count != 1) {
        // Anti-aliasing MSAA du jeu : la profondeur ne peut pas être copiée telle quelle. FSR remplace le MSAA.
        static bool s_said = false;
        if (!s_said) {
            s_said = true;
            diag::log("FSR inactif : l'anti-aliasing MSAA du jeu est activé (le couper dans les options du jeu, FSR le remplace)");
        }
        return false;
    }
    if (color.Format != DXGI_FORMAT_R11G11B10_FLOAT || color.MipLevels != 1 || color.SampleDesc.Count != 1 ||
        depth.Width != color.Width || depth.Height != color.Height ||
        (depth.Format != DXGI_FORMAT_D24_UNORM_S8_UINT && depth.Format != DXGI_FORMAT_R24G8_TYPELESS)) {
        return false;
    }
    const UINT width = static_cast<UINT>(color.Width);
    if (!create_shared() ||
        !create_sized(g_current, g_retired, width, color.Height, width, color.Height, color.Format,
                      upscale)) {
        return false;
    }
    Sized& sized = g_current;
    if (upscale != g_upscaling) {
        g_upscaling = upscale;
        g_count = 0;  // les mesures en attente sont celles de l'autre mode
        g_sum = Cost{};
        g_worst = 0;
    }
    if (g_frequency && !g_queries) {
        create_timer();
    }
    const bool timed = g_frequency && g_queries;
    const UINT slot = static_cast<UINT>(g_count % kTimings);
    if (timed) {
        if (g_count >= kTimings) {
            read_timing(slot);
        }
        ++g_count;
        g_split[slot] = false;
        in.list->EndQuery(g_queries, D3D12_QUERY_TYPE_TIMESTAMP, slot * kStamps);
    }
    const auto stamp = [&](UINT index) {
        if (timed) {
            in.list->EndQuery(g_queries, D3D12_QUERY_TYPE_TIMESTAMP, slot * kStamps + index);
        }
    };
    const auto finish = [&] {
        if (timed) {
            stamp(3);
            in.list->ResolveQueryData(g_queries, D3D12_QUERY_TYPE_TIMESTAMP, slot * kStamps, kStamps, g_times,
                                      slot * kStamps * sizeof(UINT64));
        }
    };
    prepare_inputs(in, sized);
    if (!upscale) {
        g_opaque_ready = false;
        stamp(1);
        stamp(2);
        finish();
        return true;
    }

    D3D12_RESOURCE_BARRIER barrier = transition(in.color, in.color_state, kRead);
    in.list->ResourceBarrier(1, &barrier);
    stamp(1);

    // Compté dans le temps de FSR (entre les deux horodatages).
    const bool reactive = g_opaque_ready && g_opaque && sized.reactive && !g_reactive_refused && generate_reactive(in);
    g_opaque_ready = false;

    ffxDispatchDescUpscale desc{};
    desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    desc.commandList = in.list;
    desc.color = ffxApiGetResourceDX12(in.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.depth = ffxApiGetResourceDX12(sized.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.motionVectors = ffxApiGetResourceDX12(sized.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    desc.output = ffxApiGetResourceDX12(sized.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    if (reactive) {
        desc.reactive = ffxApiGetResourceDX12(sized.reactive, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    }
    desc.jitterOffset = {in.jitter_x, in.jitter_y};
    desc.motionVectorScale = {1, 1};  // déjà en pixels
    desc.renderSize = {in.render_width ? in.render_width : sized.width, in.render_height ? in.render_height : sized.height};
    desc.upscaleSize = {sized.width, sized.height};
    desc.sharpness = g_sharpness.load();
    desc.enableSharpening = desc.sharpness > 0;
    desc.frameTimeDelta = in.frame_ms;
    desc.preExposure = 1;
    desc.reset = in.reset || !in.camera.continuous;
    desc.cameraNear = in.camera.near_plane;
    desc.cameraFar = in.camera.far_plane;
    desc.cameraFovAngleVertical = in.camera.fov_y;
    desc.viewSpaceToMetersFactor = 1;
    const ffxReturnCode_t code = run_upscale(g_current.context, desc);
    if (reactive) {
        const D3D12_RESOURCE_BARRIER rest =
            transition(sized.reactive, kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        in.list->ResourceBarrier(1, &rest);
    }
    if (code != FFX_API_RETURN_OK) {
        // La scène n'a pas été touchée : on lui rend son état.
        barrier = transition(in.color, kRead, in.color_state);
        in.list->ResourceBarrier(1, &barrier);
        fail("lancement de FSR", code);
        return true;  // des commandes ont été enregistrées : l'appelant doit rebrancher
    }

    stamp(2);
    const D3D12_RESOURCE_BARRIER to_copy[] = {
        transition(sized.output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
        transition(in.color, kRead, D3D12_RESOURCE_STATE_COPY_DEST),
    };
    in.list->ResourceBarrier(2, to_copy);
    in.list->CopyResource(in.color, sized.output);
    const D3D12_RESOURCE_BARRIER back[] = {
        transition(sized.output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        transition(in.color, D3D12_RESOURCE_STATE_COPY_DEST, in.color_state),
    };
    in.list->ResourceBarrier(2, back);
    g_upscaled_state.store(in.color_state);
    g_upscaled_list.store(in.list);
    g_upscaled_color.store(in.color);
    finish();
    return true;
}

}  // namespace

bool capture_opaque(ID3D12GraphicsCommandList* list, ID3D12Resource* color, UINT width, UINT height) {
    const std::lock_guard lock(g_mutex);
    if (g_failed || g_reactive_refused || !list || !color) {
        return false;
    }
    if (g_device == nullptr && FAILED(list->GetDevice(IID_PPV_ARGS(&g_device)))) {
        return false;
    }
    const D3D12_RESOURCE_DESC desc = color->GetDesc();
    if (desc.Format != DXGI_FORMAT_R11G11B10_FLOAT || width == 0 || height == 0 || width > desc.Width ||
        height > desc.Height) {
        return false;
    }
    if (!g_opaque || g_opaque_width != desc.Width || g_opaque_height != desc.Height) {
        release(g_opaque_retired);
        g_opaque_retired = g_opaque;
        g_opaque = create_texture(static_cast<UINT>(desc.Width), desc.Height, desc.Format,
                                  D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
        g_opaque_width = desc.Width;
        g_opaque_height = desc.Height;
        if (!g_opaque) {
            return false;
        }
    }
    D3D12_RESOURCE_BARRIER barrier =
        transition(color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = g_opaque;
    target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION source = target;
    source.pResource = color;
    const D3D12_BOX box{0, 0, 0, width, height, 1};
    list->CopyTextureRegion(&target, 0, 0, 0, &source, &box);
    barrier = transition(color, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->ResourceBarrier(1, &barrier);
    g_opaque_region_width = width;
    g_opaque_region_height = height;
    g_opaque_ready = true;
    return true;
}

void discard_opaque() {
    const std::lock_guard lock(g_mutex);
    g_opaque_ready = false;
}

bool take_upscaled(const void* list, ID3D12Resource*& color, D3D12_RESOURCE_STATES& state) {
    if (g_upscaled_list.load() != list) {
        return false;
    }
    color = g_upscaled_color.exchange(nullptr);
    g_upscaled_list.store(nullptr);
    state = g_upscaled_state.load();
    return color != nullptr;
}

bool take_reactive_textures(ID3D12Resource*& mask, ID3D12Resource*& opaque) {
    // Sans attente : le thread qui tient le verrou peut attendre un thread de FidelityFX, qui passe ici.
    std::unique_lock lock(g_mutex, std::try_to_lock);
    if (!lock.owns_lock() || !g_reactive_made) {
        return false;
    }
    g_reactive_made = false;
    mask = g_current.reactive;
    opaque = g_opaque;
    return mask != nullptr && opaque != nullptr;
}

unsigned take_reactive_count() {
    const std::lock_guard lock(g_mutex);
    const unsigned count = g_reactive_count;
    g_reactive_count = 0;
    return count;
}

void set_sharpness(float sharpness) { g_sharpness = std::clamp(sharpness, 0.0f, 1.0f); }

void set_timestamp_frequency(UINT64 ticks_per_second) {
    const std::lock_guard lock(g_mutex);
    g_frequency = ticks_per_second;
}

void set_version(int major) {
    const std::lock_guard lock(g_mutex);
    g_major = major;
}

Cost take_cost() {
    const std::lock_guard lock(g_mutex);
    const Cost cost = average(g_sum);
    g_sum = Cost{};
    g_worst = 0;
    return cost;
}

Totals totals() {
    const std::lock_guard lock(g_mutex);
    return g_totals;
}

bool quality_ratio(int mode, float& ratio) {
    if (!g_ffx.Query) {
        return false;
    }
    ffxQueryDescUpscaleGetUpscaleRatioFromQualityMode query{};
    query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETUPSCALERATIOFROMQUALITYMODE;
    query.qualityMode = static_cast<uint32_t>(mode);
    query.pOutUpscaleRatio = &ratio;
    return g_ffx.Query(nullptr, &query.header) == FFX_API_RETURN_OK;
}

bool failed() {
    const std::lock_guard lock(g_mutex);
    return g_failed;
}

void shutdown() {
    const std::lock_guard lock(g_mutex);
    release(g_retired);
    release(g_current);
    g_pending = Pending{};
    release(g_pipeline);
    release(g_root);
    release(g_queries);
    release(g_times);
    release(g_device);
    g_count = 0;
    g_failed = false;
}

}  // namespace fsr
