// Compare slots.h aux vtables de l'interface C du SDK Windows.
#define CINTERFACE
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstddef>

#include "hooks/slots.h"

#define CHECK_SLOT(interface_name, method, constant) \
    static_assert(offsetof(interface_name##Vtbl, method) == hooks::slot::constant * sizeof(void*), #method)

CHECK_SLOT(ID3D12Object, SetName, kObjectSetName);

CHECK_SLOT(ID3D12Device, CreateGraphicsPipelineState, kDeviceCreateGraphicsPipelineState);
CHECK_SLOT(ID3D12Device, CreateCommandList, kDeviceCreateCommandList);
CHECK_SLOT(ID3D12Device, CreateComputePipelineState, kDeviceCreateComputePipelineState);
CHECK_SLOT(ID3D12Device, CreateDescriptorHeap, kDeviceCreateDescriptorHeap);
CHECK_SLOT(ID3D12Device, CreateConstantBufferView, kDeviceCreateConstantBufferView);
CHECK_SLOT(ID3D12Device, CreateShaderResourceView, kDeviceCreateShaderResourceView);
CHECK_SLOT(ID3D12Device, CreateUnorderedAccessView, kDeviceCreateUnorderedAccessView);
CHECK_SLOT(ID3D12Device, CopyDescriptors, kDeviceCopyDescriptors);
CHECK_SLOT(ID3D12Device, CopyDescriptorsSimple, kDeviceCopyDescriptorsSimple);
CHECK_SLOT(ID3D12Device, CreateRootSignature, kDeviceCreateRootSignature);
CHECK_SLOT(ID3D12Device, CreateSampler, kDeviceCreateSampler);
CHECK_SLOT(ID3D12Device, CreateRenderTargetView, kDeviceCreateRenderTargetView);
CHECK_SLOT(ID3D12Device, CreateDepthStencilView, kDeviceCreateDepthStencilView);
CHECK_SLOT(ID3D12Device, CreateCommittedResource, kDeviceCreateCommittedResource);
CHECK_SLOT(ID3D12Device, CreateHeap, kDeviceCreateHeap);
CHECK_SLOT(ID3D12Device, CreatePlacedResource, kDeviceCreatePlacedResource);
CHECK_SLOT(ID3D12Device4, CreateCommandList1, kDeviceCreateCommandList1);

CHECK_SLOT(ID3D12CommandQueue, ExecuteCommandLists, kQueueExecuteCommandLists);

CHECK_SLOT(ID3D12GraphicsCommandList, Reset, kListReset);
CHECK_SLOT(ID3D12GraphicsCommandList, DrawInstanced, kListDrawInstanced);
CHECK_SLOT(ID3D12GraphicsCommandList, DrawIndexedInstanced, kListDrawIndexedInstanced);
CHECK_SLOT(ID3D12GraphicsCommandList, Dispatch, kListDispatch);
CHECK_SLOT(ID3D12GraphicsCommandList, CopyTextureRegion, kListCopyTextureRegion);
CHECK_SLOT(ID3D12GraphicsCommandList, CopyResource, kListCopyResource);
CHECK_SLOT(ID3D12GraphicsCommandList, ResolveSubresource, kListResolveSubresource);
CHECK_SLOT(ID3D12GraphicsCommandList, RSSetViewports, kListRSSetViewports);
CHECK_SLOT(ID3D12GraphicsCommandList, RSSetScissorRects, kListRSSetScissorRects);
CHECK_SLOT(ID3D12GraphicsCommandList, CopyBufferRegion, kListCopyBufferRegion);
CHECK_SLOT(ID3D12GraphicsCommandList, ResourceBarrier, kListResourceBarrier);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRootConstantBufferView, kListSetComputeRootCbv);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootConstantBufferView, kListSetGraphicsRootCbv);
CHECK_SLOT(ID3D12GraphicsCommandList, IASetPrimitiveTopology, kListIASetPrimitiveTopology);
CHECK_SLOT(ID3D12GraphicsCommandList, SetPredication, kListSetPredication);
CHECK_SLOT(ID3D12GraphicsCommandList, IASetIndexBuffer, kListIASetIndexBuffer);
CHECK_SLOT(ID3D12GraphicsCommandList, IASetVertexBuffers, kListIASetVertexBuffers);
CHECK_SLOT(ID3D12GraphicsCommandList, OMSetRenderTargets, kListOMSetRenderTargets);
CHECK_SLOT(ID3D12GraphicsCommandList, ClearDepthStencilView, kListClearDepthStencilView);
CHECK_SLOT(ID3D12GraphicsCommandList, ClearRenderTargetView, kListClearRenderTargetView);
CHECK_SLOT(ID3D12GraphicsCommandList, BeginEvent, kListBeginEvent);
CHECK_SLOT(ID3D12GraphicsCommandList, ExecuteIndirect, kListExecuteIndirect);
CHECK_SLOT(ID3D12GraphicsCommandList, SetPipelineState, kListSetPipelineState);
CHECK_SLOT(ID3D12GraphicsCommandList, SetDescriptorHeaps, kListSetDescriptorHeaps);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRootSignature, kListSetComputeRootSignature);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootSignature, kListSetGraphicsRootSignature);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRootDescriptorTable, kListSetComputeRootTable);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootDescriptorTable, kListSetGraphicsRootTable);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRoot32BitConstant, kListSetComputeRootConstant);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRoot32BitConstant, kListSetGraphicsRootConstant);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRoot32BitConstants, kListSetComputeRootConstants);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRoot32BitConstants, kListSetGraphicsRootConstants);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRootShaderResourceView, kListSetComputeRootSrv);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootShaderResourceView, kListSetGraphicsRootSrv);
CHECK_SLOT(ID3D12GraphicsCommandList, SetComputeRootUnorderedAccessView, kListSetComputeRootUav);
CHECK_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootUnorderedAccessView, kListSetGraphicsRootUav);

CHECK_SLOT(IDXGIFactory, CreateSwapChain, kFactoryCreateSwapChain);
CHECK_SLOT(IDXGIFactory2, CreateSwapChainForHwnd, kFactoryCreateSwapChainForHwnd);
CHECK_SLOT(IDXGISwapChain, Present, kSwapChainPresent);
CHECK_SLOT(IDXGISwapChain1, Present1, kSwapChainPresent1);
