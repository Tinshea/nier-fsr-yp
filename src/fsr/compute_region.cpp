#include "fsr/compute_region.h"

#include <windows.h>

#include <d3dcompiler.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>

#include "diag/log.h"
#include "fsr/compute_shaders.h"
#include "fsr/region.h"

namespace compute_region {
namespace {

using Microsoft::WRL::ComPtr;

struct Known {
    UINT64 hash;  // FNV-1a du code (comme capture/inventory)
    UINT group_x, group_y;
    const char* name;
    const char* source;  // version réécrite
    bool faster;         // utile aussi au ratio 1
};
constexpr Known kKnown[] = {
    {0x11e6397451c64d43ull, 32, 18, "sondes de reflet les plus proches", compute_shaders::kProbes, true},
    {0x3d6ebaa85147b6efull, 32, 30, "lumières par tuile", compute_shaders::kLights, false},
};

struct Entry {
    const Known* known = nullptr;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root;
    UINT node_mask = 0;
    CreateFn create = nullptr;
    // Par ratio en millièmes ; kGameCode : le code du jeu, quand son pipeline a reçu la version rapide. Nul : en
    // préparation ou impossible.
    std::map<int, ComPtr<ID3D12PipelineState>> versions;
};

constexpr int kGameCode = 0;

std::shared_mutex g_mutex;
std::unordered_map<const void*, Entry> g_pipelines;
std::atomic<unsigned> g_reduced{0};
diag::Flag g_full{L"nier_fsr_fullcompute.flag"};
diag::Flag g_game{L"nier_fsr_gamecompute.flag"};

UINT64 fnv(const D3D12_SHADER_BYTECODE& code) {
    const auto* bytes = static_cast<const unsigned char*>(code.pShaderBytecode);
    UINT64 hash = 1469598103934665603ull;
    for (SIZE_T i = 0; i < code.BytecodeLength; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

const Known* known_for(const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc) {
    if (!desc.CS.pShaderBytecode || !desc.CS.BytecodeLength) return nullptr;
    const UINT64 hash = fnv(desc.CS);
    for (const Known& known : kKnown) {
        if (known.hash == hash) return &known;
    }
    return nullptr;
}

ComPtr<ID3DBlob> compile(const Known& known, int ratio) {
    char text[32];
    std::snprintf(text, sizeof(text), "%d.%03d", ratio / 1000, ratio % 1000);
    const D3D_SHADER_MACRO macros[] = {{"RATIO", text}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> code, errors;
    const HRESULT result = D3DCompile(known.source, std::strlen(known.source), nullptr, macros, nullptr, "main",
                                      "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(result)) {
        diag::log("calcul du jeu : compilation impossible (%s, 0x%08lx)", known.name, result);
        return nullptr;
    }
    return code;
}

// Sur un fil à part : compile la version du calcul pour ce ratio et l'installe.
void build(const void* pipeline, Entry entry, int ratio) {
    const ComPtr<ID3DBlob> code = compile(*entry.known, ratio);
    if (!code) return;
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = entry.root.Get();
    desc.NodeMask = entry.node_mask;
    desc.CS = {code->GetBufferPointer(), code->GetBufferSize()};
    ComPtr<ID3D12PipelineState> made;
    const HRESULT result = entry.create(entry.device.Get(), &desc, IID_PPV_ARGS(&made));
    if (FAILED(result)) {
        diag::log("calcul du jeu : version corrigée impossible (%s, 0x%08lx), le shader du jeu reste", entry.known->name,
                  result);
        return;
    }
    const std::unique_lock lock(g_mutex);
    const auto found = g_pipelines.find(pipeline);
    // L'adresse a pu resservir à un autre pipeline entre-temps.
    if (found == g_pipelines.end() || found->second.known != entry.known || found->second.root != entry.root) return;
    found->second.versions[ratio] = made;
    diag::log("calcul du jeu : version corrigée prête (%s, ratio %.3f)", entry.known->name, ratio / 1000.0);
}

void remember(ID3D12Device* device, const void* pipeline, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
              CreateFn create, const Known* known, ComPtr<ID3D12PipelineState> game) {
    const std::unique_lock lock(g_mutex);
    g_pipelines.erase(pipeline);
    if (!known) return;
    Entry entry;
    entry.known = known;
    entry.device = device;
    entry.root = desc.pRootSignature;
    entry.node_mask = desc.NodeMask;
    entry.create = create;
    if (game) entry.versions[kGameCode] = std::move(game);
    g_pipelines[pipeline] = std::move(entry);
}

}  // namespace

HRESULT create_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** pipeline,
                        CreateFn create) {
    const Known* known = desc && pipeline ? known_for(*desc) : nullptr;
    if (known && known->faster) {
        if (const ComPtr<ID3DBlob> code = compile(*known, 1000)) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC fast = *desc;
            fast.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            fast.CachedPSO = {};
            if (SUCCEEDED(create(device, &fast, riid, pipeline)) && *pipeline) {
                // Le code du jeu reste disponible pour comparer (nier_fsr_gamecompute.flag).
                ComPtr<ID3D12PipelineState> game;
                create(device, desc, IID_PPV_ARGS(&game));
                remember(device, *pipeline, *desc, create, known, game);
                diag::log("calcul du jeu reconnu et remplacé par sa version rapide : %s", known->name);
                return S_OK;
            }
        }
    }
    const HRESULT result = create(device, desc, riid, pipeline);
    if (SUCCEEDED(result) && desc && pipeline && *pipeline) {
        on_pipeline(device, static_cast<ID3D12PipelineState*>(*pipeline), *desc, create);
    }
    return result;
}

void on_pipeline(ID3D12Device* device, ID3D12PipelineState* pipeline, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
                 CreateFn create) {
    const Known* known = known_for(desc);
    remember(device, pipeline, desc, create, known, nullptr);
    if (known) diag::log("calcul du jeu reconnu : %s", known->name);
}

ID3D12PipelineState* adjust(const void* pipeline, UINT& x, UINT& y) {
    // Ces deux calculs lisent la profondeur de la scène : ils viennent toujours après la pré-passe, dans la zone.
    if (!pipeline) return nullptr;
    const bool reduced = region::enabled() && region::ratio() > 1.0f;
    const int ratio = reduced ? static_cast<int>(std::lround(region::ratio() * 1000)) : 1000;
    const bool full = g_full.read(), game_code = full || g_game.read();
    const Known* known = nullptr;
    ID3D12PipelineState* version = nullptr;
    bool missing = false;
    {
        const std::shared_lock lock(g_mutex);
        const auto found = g_pipelines.find(pipeline);
        if (found == g_pipelines.end()) return nullptr;
        known = found->second.known;
        // Au ratio 1, le pipeline du jeu convient déjà.
        const int key = game_code ? kGameCode : ratio;
        const auto made = found->second.versions.find(key);
        missing = reduced && !game_code && made == found->second.versions.end();
        // Les versions ne sont jamais détruites tant que le pipeline du jeu est connu.
        if (made != found->second.versions.end()) version = made->second.Get();
    }
    if (missing) {
        const std::unique_lock lock(g_mutex);
        const auto found = g_pipelines.find(pipeline);
        if (found != g_pipelines.end() && found->second.versions.emplace(ratio, nullptr).second) {
            std::thread(build, pipeline, found->second, ratio).detach();
        }
    }
    if (!reduced || full) return version;
    // Seulement le lancement sur tout l'écran, tel que le jeu le fait.
    const UINT width = x * known->group_x, height = y * known->group_y;
    UINT render_width = 0, render_height = 0;
    region::render_size(width, height, render_width, render_height);
    if (!render_width || !render_height || render_width >= width) return version;
    const UINT new_x = (render_width + known->group_x - 1) / known->group_x;
    const UINT new_y = (render_height + known->group_y - 1) / known->group_y;
    if (g_reduced.fetch_add(1) == 0) {
        diag::log("calcul du jeu réduit à la zone de rendu : %s, %ux%u groupes au lieu de %ux%u", known->name, new_x,
                  new_y, x, y);
    }
    x = new_x < x ? new_x : x;
    y = new_y < y ? new_y : y;
    return version;
}

}  // namespace compute_region
