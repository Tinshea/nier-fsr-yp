// Positions des méthodes dans les vtables COM. Vérifiées à la compilation par slots_check.cpp.
#pragma once

namespace hooks::slot {

constexpr unsigned kObjectSetName = 6;

constexpr unsigned kDeviceCreateGraphicsPipelineState = 10;
constexpr unsigned kDeviceCreateComputePipelineState = 11;
constexpr unsigned kDeviceCreateDescriptorHeap = 14;
constexpr unsigned kDeviceCreateConstantBufferView = 17;
constexpr unsigned kDeviceCreateShaderResourceView = 18;
constexpr unsigned kDeviceCreateUnorderedAccessView = 19;
constexpr unsigned kDeviceCopyDescriptors = 23;
constexpr unsigned kDeviceCopyDescriptorsSimple = 24;
constexpr unsigned kDeviceCreateCommandList = 12;
constexpr unsigned kDeviceCreateRootSignature = 16;
constexpr unsigned kDeviceCreateSampler = 22;
constexpr unsigned kDeviceCreateRenderTargetView = 20;
constexpr unsigned kDeviceCreateDepthStencilView = 21;
constexpr unsigned kDeviceCreateCommittedResource = 27;
constexpr unsigned kDeviceCreateHeap = 28;
constexpr unsigned kDeviceCreatePlacedResource = 29;
constexpr unsigned kDeviceCreateCommandList1 = 51;

constexpr unsigned kQueueExecuteCommandLists = 10;

constexpr unsigned kListReset = 10;
constexpr unsigned kListDrawInstanced = 12;
constexpr unsigned kListDrawIndexedInstanced = 13;
constexpr unsigned kListDispatch = 14;
constexpr unsigned kListCopyBufferRegion = 15;
constexpr unsigned kListCopyTextureRegion = 16;
constexpr unsigned kListCopyResource = 17;
constexpr unsigned kListResolveSubresource = 19;
constexpr unsigned kListIASetPrimitiveTopology = 20;
constexpr unsigned kListRSSetViewports = 21;
constexpr unsigned kListRSSetScissorRects = 22;
constexpr unsigned kListSetPipelineState = 25;
constexpr unsigned kListResourceBarrier = 26;
constexpr unsigned kListSetDescriptorHeaps = 28;
// Les paramètres racine vont par paires : calcul, puis dessin à la position suivante.
constexpr unsigned kListSetComputeRootSignature = 29;
constexpr unsigned kListSetGraphicsRootSignature = 30;
constexpr unsigned kListSetComputeRootTable = 31;
constexpr unsigned kListSetGraphicsRootTable = 32;
constexpr unsigned kListSetComputeRootConstant = 33;
constexpr unsigned kListSetGraphicsRootConstant = 34;
constexpr unsigned kListSetComputeRootConstants = 35;
constexpr unsigned kListSetGraphicsRootConstants = 36;
constexpr unsigned kListSetComputeRootCbv = 37;
constexpr unsigned kListSetGraphicsRootCbv = 38;
constexpr unsigned kListSetComputeRootSrv = 39;
constexpr unsigned kListSetGraphicsRootSrv = 40;
constexpr unsigned kListSetComputeRootUav = 41;
constexpr unsigned kListSetGraphicsRootUav = 42;
constexpr unsigned kListIASetIndexBuffer = 43;
constexpr unsigned kListIASetVertexBuffers = 44;
constexpr unsigned kListOMSetRenderTargets = 46;
constexpr unsigned kListClearDepthStencilView = 47;
constexpr unsigned kListClearRenderTargetView = 48;
constexpr unsigned kListSetPredication = 55;
constexpr unsigned kListBeginEvent = 57;
constexpr unsigned kListExecuteIndirect = 59;

constexpr unsigned kFactoryCreateSwapChain = 10;
constexpr unsigned kFactoryCreateSwapChainForHwnd = 15;
constexpr unsigned kSwapChainPresent = 8;
constexpr unsigned kSwapChainPresent1 = 22;

}  // namespace hooks::slot
