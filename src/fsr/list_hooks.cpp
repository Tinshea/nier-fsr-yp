#include "fsr/list_hooks.h"

#include <atomic>
#include <shared_mutex>
#include <unordered_map>

#include "diag/log.h"
#include "diag/hook_cost.h"
#include "fsr/pipeline_memo.h"
#include "fsr/region.h"
#include "fsr/shadow_once.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace list_state {
namespace {

namespace slot = hooks::slot;

using List = ID3D12GraphicsCommandList;
using HeapsFn = void(STDMETHODCALLTYPE*)(List*, UINT, ID3D12DescriptorHeap* const*);
using PipelineFn = void(STDMETHODCALLTYPE*)(List*, ID3D12PipelineState*);
using SignatureFn = void(STDMETHODCALLTYPE*)(List*, ID3D12RootSignature*);
using TableFn = void(STDMETHODCALLTYPE*)(List*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
using ConstantFn = void(STDMETHODCALLTYPE*)(List*, UINT, UINT, UINT);
using ConstantsFn = void(STDMETHODCALLTYPE*)(List*, UINT, UINT, const void*, UINT);
using AddressFn = void(STDMETHODCALLTYPE*)(List*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);

template <typename Function>
Function original(List* list, unsigned index) {
    return hooks::original_cached<Function>(list, index);
}

void STDMETHODCALLTYPE heaps_hook(List* self, UINT count, ID3D12DescriptorHeap* const* heaps) {
    diag::hook_cost::Scope cost;
    on_heaps(self, count, heaps);
    cost.stop();
    original<HeapsFn>(self, slot::kListSetDescriptorHeaps)(self, count, heaps);
}

std::shared_mutex g_variants_mutex;
std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> g_variant;
std::atomic<bool> g_any_variant{false};
// P4 : variantes liées dans tous les cas (pas seulement dans la zone réduite).
std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> g_always;
std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> g_window;
std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> g_measured;  // recherche (capture/pass_swap)
std::atomic<unsigned> g_variants_version{1};  // change après chaque modification de ces quatre tableaux

struct Variants {
    ID3D12PipelineState* measured = nullptr;
    ID3D12PipelineState* window = nullptr;
    ID3D12PipelineState* region = nullptr;
    ID3D12PipelineState* always = nullptr;
};

// Les versions de ce pipeline, sans verrou tant que les tableaux ne changent pas.
Variants variants_of(const void* game) {
    struct Tag;
    const unsigned version = g_variants_version.load(std::memory_order_acquire);
    return thread_memo<Variants, Tag>().get(game, version, [](const void* pipeline) {
        auto* key = static_cast<ID3D12PipelineState*>(const_cast<void*>(pipeline));
        const std::shared_lock lock(g_variants_mutex);
        const auto in = [key](const auto& map) -> ID3D12PipelineState* {
            const auto found = map.find(key);
            return found != map.end() ? found->second : nullptr;
        };
        return Variants{in(g_measured), in(g_window), in(g_variant), in(g_always)};
    });
}

void variants_changed() { g_variants_version.fetch_add(1, std::memory_order_release); }

void STDMETHODCALLTYPE pipeline_hook(List* self, ID3D12PipelineState* pipeline) {
    diag::hook_cost::Scope cost;
    on_pipeline(self, pipeline);
    replaced_pipeline(self) = nullptr;  // le jeu remplace la version que nous avions branchée
    cost.stop();
    original<PipelineFn>(self, slot::kListSetPipelineState)(self, pipeline);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE signature_hook(List* self, ID3D12RootSignature* signature) {
    diag::hook_cost::Scope cost;
    on_signature(self, bind, signature);
    cost.stop();
    original<SignatureFn>(self, index)(self, signature);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE table_hook(List* self, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE handle) {
    diag::hook_cost::Scope cost;
    on_table(self, bind, root, handle);
    cost.stop();
    original<TableFn>(self, index)(self, root, handle);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE constant_hook(List* self, UINT root, UINT value, UINT offset) {
    diag::hook_cost::Scope cost;
    on_constants(self, bind, root, 1, &value, offset);
    cost.stop();
    original<ConstantFn>(self, index)(self, root, value, offset);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE constants_hook(List* self, UINT root, UINT count, const void* data, UINT offset) {
    diag::hook_cost::Scope cost;
    on_constants(self, bind, root, count, data, offset);
    cost.stop();
    original<ConstantsFn>(self, index)(self, root, count, data, offset);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE srv_hook(List* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    diag::hook_cost::Scope cost;
    on_srv(self, bind, root, address);
    cost.stop();
    original<AddressFn>(self, index)(self, root, address);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE uav_hook(List* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    diag::hook_cost::Scope cost;
    on_uav(self, bind, root, address);
    cost.stop();
    original<AddressFn>(self, index)(self, root, address);
}

}  // namespace

void patch_list(void* list) {
    const auto patch = [list](unsigned index, auto* detour) {
        hooks::patch_vtable(list, index, reinterpret_cast<void*>(detour), hooks::kListGroup);
    };
    patch(slot::kListSetDescriptorHeaps, &heaps_hook);
    patch(slot::kListSetPipelineState, &pipeline_hook);
    patch(slot::kListSetComputeRootSignature, &signature_hook<kCompute, slot::kListSetComputeRootSignature>);
    patch(slot::kListSetGraphicsRootSignature, &signature_hook<kGraphics, slot::kListSetGraphicsRootSignature>);
    patch(slot::kListSetComputeRootTable, &table_hook<kCompute, slot::kListSetComputeRootTable>);
    patch(slot::kListSetGraphicsRootTable, &table_hook<kGraphics, slot::kListSetGraphicsRootTable>);
    patch(slot::kListSetComputeRootConstant, &constant_hook<kCompute, slot::kListSetComputeRootConstant>);
    patch(slot::kListSetGraphicsRootConstant, &constant_hook<kGraphics, slot::kListSetGraphicsRootConstant>);
    patch(slot::kListSetComputeRootConstants, &constants_hook<kCompute, slot::kListSetComputeRootConstants>);
    patch(slot::kListSetGraphicsRootConstants, &constants_hook<kGraphics, slot::kListSetGraphicsRootConstants>);
    patch(slot::kListSetComputeRootSrv, &srv_hook<kCompute, slot::kListSetComputeRootSrv>);
    patch(slot::kListSetGraphicsRootSrv, &srv_hook<kGraphics, slot::kListSetGraphicsRootSrv>);
    patch(slot::kListSetComputeRootUav, &uav_hook<kCompute, slot::kListSetComputeRootUav>);
    patch(slot::kListSetGraphicsRootUav, &uav_hook<kGraphics, slot::kListSetGraphicsRootUav>);
}

Calls original_calls(List* list) {
    Calls calls{};
    calls.heaps = original<HeapsFn>(list, slot::kListSetDescriptorHeaps);
    calls.pipeline = original<PipelineFn>(list, slot::kListSetPipelineState);
    for (unsigned bind = 0; bind < 2; ++bind) {
        calls.signature[bind] = original<SignatureFn>(list, slot::kListSetComputeRootSignature + bind);
        calls.table[bind] = original<TableFn>(list, slot::kListSetComputeRootTable + bind);
        calls.constants[bind] = original<ConstantsFn>(list, slot::kListSetComputeRootConstants + bind);
        calls.cbv[bind] = original<AddressFn>(list, slot::kListSetComputeRootCbv + bind);
        calls.srv[bind] = original<AddressFn>(list, slot::kListSetComputeRootSrv + bind);
        calls.uav[bind] = original<AddressFn>(list, slot::kListSetComputeRootUav + bind);
    }
    return calls;
}

void set_region_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant) {
    const std::unique_lock lock(g_variants_mutex);
    g_variant[original] = variant;
    g_any_variant = true;
    variants_changed();
}

void set_window_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant) {
    const std::unique_lock lock(g_variants_mutex);
    g_window[original] = variant;
    g_any_variant = true;
    variants_changed();
}

void set_always_variant(ID3D12PipelineState* original, ID3D12PipelineState* variant) {
    const std::unique_lock lock(g_variants_mutex);
    g_always[original] = variant;
    g_any_variant = true;
    variants_changed();
}

void replace_variants(std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> region,
                      std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> window,
                      std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> always) {
    const std::unique_lock lock(g_variants_mutex);
    g_variant = std::move(region);
    g_window = std::move(window);
    g_always = std::move(always);
    g_any_variant = !g_variant.empty() || !g_window.empty() || !g_always.empty() || !g_measured.empty();
    variants_changed();
}

void set_measured(std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> measured) {
    const std::unique_lock lock(g_variants_mutex);
    if (measured.empty() && g_measured.empty()) return;
    g_measured = std::move(measured);
    g_any_variant = true;  // le reste ensuite : une liste en cours doit pouvoir reprendre le pipeline du jeu
    variants_changed();
}

void on_list_reset(ID3D12GraphicsCommandList* list) { replaced_pipeline(list) = nullptr; }

void choose_pipeline(ID3D12GraphicsCommandList* list) {
    if (ours_active()) {
        return;
    }
    const bool once = shadow_once::active();
    const bool variants = g_any_variant.load(std::memory_order_relaxed);
    ID3D12PipelineState*& ours = replaced_pipeline(list);
    if (!variants && !once && !ours) {
        return;
    }
    ID3D12PipelineState* const game = current_pipeline(list);
    if (!game) {
        return;
    }
    ID3D12PipelineState* wanted = once ? shadow_once::choose(list, game) : nullptr;
    if (variants) {
        const Variants known = variants_of(game);
        if (!wanted) {
            wanted = known.measured;
        }
        if (!wanted && known.window) {
            const bool active = region::active(list);
            static std::atomic<unsigned> seen{0};
            const unsigned n = seen++;
            if (n < 3 || n % 600 == 0) {
                diag::log("P2 : brouillard local dessiné : zone %s, cible %s", active ? "active" : "inactive",
                          region::reduced(list) ? "réduite" : "fixe");
            }
            if (active) {
                wanted = known.window;
            }
        }
        if (!wanted && known.region && region::reduced(list)) {
            wanted = known.region;
        }
        if (!wanted) {
            wanted = known.always;
        }
    }
    if (wanted && ours != wanted) {
        original<PipelineFn>(list, slot::kListSetPipelineState)(list, wanted);
        ours = wanted;
    } else if (!wanted && ours) {
        original<PipelineFn>(list, slot::kListSetPipelineState)(list, game);
        ours = nullptr;
    }
}

}  // namespace list_state
