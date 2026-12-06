#include "fsr/list_hooks.h"

#include <atomic>
#include <shared_mutex>
#include <unordered_map>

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
    on_heaps(self, count, heaps);
    original<HeapsFn>(self, slot::kListSetDescriptorHeaps)(self, count, heaps);
}

std::atomic<bool> g_alternatives{false};
std::shared_mutex g_alternatives_mutex;
std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*> g_alternative;

void STDMETHODCALLTYPE pipeline_hook(List* self, ID3D12PipelineState* pipeline) {
    on_pipeline(self, pipeline);
    ID3D12PipelineState* bound = pipeline;
    if (g_alternatives.load(std::memory_order_relaxed)) {
        const std::shared_lock lock(g_alternatives_mutex);
        const auto found = g_alternative.find(pipeline);
        if (found != g_alternative.end()) {
            bound = found->second;
        }
    }
    original<PipelineFn>(self, slot::kListSetPipelineState)(self, bound);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE signature_hook(List* self, ID3D12RootSignature* signature) {
    on_signature(self, bind, signature);
    original<SignatureFn>(self, index)(self, signature);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE table_hook(List* self, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE handle) {
    on_table(self, bind, root, handle);
    original<TableFn>(self, index)(self, root, handle);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE constant_hook(List* self, UINT root, UINT value, UINT offset) {
    on_constants(self, bind, root, 1, &value, offset);
    original<ConstantFn>(self, index)(self, root, value, offset);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE constants_hook(List* self, UINT root, UINT count, const void* data, UINT offset) {
    on_constants(self, bind, root, count, data, offset);
    original<ConstantsFn>(self, index)(self, root, count, data, offset);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE srv_hook(List* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    on_srv(self, bind, root, address);
    original<AddressFn>(self, index)(self, root, address);
}

template <Bind bind, unsigned index>
void STDMETHODCALLTYPE uav_hook(List* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    on_uav(self, bind, root, address);
    original<AddressFn>(self, index)(self, root, address);
}

}  // namespace

void patch_list(void* list) {
    const auto patch = [list](unsigned index, auto* detour) {
        hooks::patch_vtable(list, index, reinterpret_cast<void*>(detour));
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

void set_alternative(ID3D12PipelineState* original, ID3D12PipelineState* alternative) {
    const std::unique_lock lock(g_alternatives_mutex);
    g_alternative[original] = alternative;
}

void use_alternatives(bool enabled) { g_alternatives.store(enabled); }

}  // namespace list_state
