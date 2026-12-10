// Joue le rôle de NAMS : charge le plugin, puis crée device, swap chain et textures avec le rendu
// logiciel (WARP). Les imports de ce programme sont ceux que le plugin intercepte.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "entry/nams_abi.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                                 \
        }                                                             \
    } while (0)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const HMODULE module = LoadLibraryA(argv[1]);
    CHECK(module != nullptr);
    const auto entry =
        reinterpret_cast<const nams::PluginTable* (*)(const void*)>(GetProcAddress(module, "nams_plugin_entry"));
    CHECK(entry != nullptr);
    struct {
        nams::HostHeader header;
        unsigned char rest[0x50 - sizeof(nams::HostHeader)];
    } host{{0x50, 1, 0x200}, {}};
    CHECK(entry(&host) != nullptr);

    ComPtr<IDXGIFactory4> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    ComPtr<IDXGIAdapter> warp;
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = 320;
    desc.Height = 200;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> texture;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                    nullptr, IID_PPV_ARGS(&texture))));
    CHECK(SUCCEEDED(texture->SetName(L"scene_test")));

    D3D12_HEAP_DESC heap_desc{};
    heap_desc.SizeInBytes = 4 * 1024 * 1024;
    heap_desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap_desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
    ComPtr<ID3D12Heap> placed_heap;
    CHECK(SUCCEEDED(device->CreateHeap(&heap_desc, IID_PPV_ARGS(&placed_heap))));
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    ComPtr<ID3D12Resource> placed;
    CHECK(SUCCEEDED(device->CreatePlacedResource(placed_heap.Get(), 0, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr,
                                                 IID_PPV_ARGS(&placed))));

    const D3D12_COMMAND_QUEUE_DESC queue_desc{};
    ComPtr<ID3D12CommandQueue> queue;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    const HWND window = CreateWindowExW(0, L"STATIC", L"test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr,
                                        nullptr, nullptr);
    CHECK(window != nullptr);
    DXGI_SWAP_CHAIN_DESC1 chain_desc{};
    chain_desc.Width = 320;
    chain_desc.Height = 200;
    chain_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    chain_desc.SampleDesc.Count = 1;
    chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain_desc.BufferCount = 2;
    chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain;
    CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), window, &chain_desc, nullptr, nullptr, &chain)));
    CHECK(SUCCEEDED(chain->Present(0, 0)));
    const DXGI_PRESENT_PARAMETERS parameters{};
    CHECK(SUCCEEDED(chain->Present1(0, 0, &parameters)));

    // Relevé d'image : vues, command list, puis déclenchement par fichier.
    std::string folder = argv[1];
    folder = folder.substr(0, folder.find_last_of("/\\") + 1);
    DeleteFileA((folder + "nier_fsr_frame_1.txt").c_str());
    DeleteFileA((folder + "nier_fsr_dump_1_f1_velocity.raw").c_str());
    DeleteFileA((folder + "nier_fsr_dump_1_f2_velocity.raw").c_str());

    // Une texture qui se comporte comme la vitesse de NieR.
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> velocity;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                    nullptr, IID_PPV_ARGS(&velocity))));
    D3D12_DESCRIPTOR_HEAP_DESC velocity_heap_desc{};
    velocity_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    velocity_heap_desc.NumDescriptors = 1;
    ComPtr<ID3D12DescriptorHeap> velocity_heap;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&velocity_heap_desc, IID_PPV_ARGS(&velocity_heap))));
    const auto velocity_rtv = velocity_heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(velocity.Get(), nullptr, velocity_rtv);

    desc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    D3D12_DESCRIPTOR_HEAP_DESC view_desc{};
    view_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    view_desc.NumDescriptors = 1;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&view_desc, IID_PPV_ARGS(&rtv_heap))));
    view_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&view_desc, IID_PPV_ARGS(&dsv_heap))));
    const auto rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const auto dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(texture.Get(), nullptr, rtv);
    device->CreateDepthStencilView(placed.Get(), nullptr, dsv);

    D3D12_HEAP_PROPERTIES upload{};
    upload.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = 65536;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> constants_buffer;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                    IID_PPV_ARGS(&constants_buffer))));
    char* mapped = nullptr;
    CHECK(SUCCEEDED(constants_buffer->Map(0, nullptr, reinterpret_cast<void**>(&mapped))));
    std::memcpy(mapped + 256, "CAMERA-TEST", 11);
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    D3D12_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.NumParameters = 1;
    root_desc.pParameters = &parameter;
    ComPtr<ID3DBlob> blob;
    CHECK(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)));
    ComPtr<ID3D12RootSignature> root_signature;
    CHECK(SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&root_signature))));
    DeleteFileA((folder + "nier_fsr_cb_1.bin").c_str());

    ComPtr<ID3D12CommandAllocator> allocator;
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
    UINT64 fence_value = 0;

    CHECK(std::ofstream(folder + "nier_fsr_capture.flag").good());
    Sleep(600);
    for (int frame = 0; frame < 30; ++frame) {
        CHECK(SUCCEEDED(allocator->Reset()));
        CHECK(SUCCEEDED(list->Reset(allocator.Get(), nullptr)));
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = texture.Get();
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &barrier);
        list->SetGraphicsRootSignature(root_signature.Get());
        list->SetGraphicsRootConstantBufferView(0, constants_buffer->GetGPUVirtualAddress() + 256);
        const D3D12_VIEWPORT viewport{0, 0, 320, 200, 0, 1};
        list->RSSetViewports(1, &viewport);
        list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        const float color[4] = {0, 0, 0, 1};
        list->ClearRenderTargetView(rtv, color, 0, nullptr);
        list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        D3D12_RESOURCE_BARRIER move{};
        move.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        move.Transition.pResource = velocity.Get();
        move.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        move.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &move);
        const float neutral[4] = {127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 0.0f};
        list->ClearRenderTargetView(velocity_rtv, neutral, 0, nullptr);
        move.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        move.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        list->ResourceBarrier(1, &move);
        std::swap(move.Transition.StateBefore, move.Transition.StateAfter);
        move.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        move.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        list->ResourceBarrier(1, &move);
        CHECK(SUCCEEDED(list->Close()));
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        CHECK(SUCCEEDED(queue->Signal(fence.Get(), ++fence_value)));
        CHECK(SUCCEEDED(fence->SetEventOnCompletion(fence_value, nullptr)));
        CHECK(SUCCEEDED(chain->Present(0, 0)));
    }
    // Deux images successives complètes, chacune avec sa copie.
    CHECK(std::ifstream(folder + "nier_fsr_dump_1_f2_velocity.raw").good());
    std::ifstream dump_file(folder + "nier_fsr_dump_1_f1_velocity.raw", std::ios::binary);
    std::string header;
    CHECK(std::getline(dump_file, header));
    CHECK(header == "NFSR 28 320 200 1280");
    unsigned char pixel[4] = {};
    CHECK(dump_file.read(reinterpret_cast<char*>(pixel), 4));
    CHECK((pixel[0] == 127 || pixel[0] == 128) && (pixel[1] == 127 || pixel[1] == 128) && pixel[2] == 0 &&
          pixel[3] == 0);
    CHECK(SUCCEEDED(device->GetDeviceRemovedReason()));
    std::ifstream cb_file(folder + "nier_fsr_cb_1.bin", std::ios::binary);
    std::stringstream cb_content;
    cb_content << cb_file.rdbuf();
    CHECK(cb_content.str().find("CAMERA-TEST") != std::string::npos);
    CHECK(cb_content.str().find("graphics") != std::string::npos);
    std::ifstream report_file(folder + "nier_fsr_frame_1.txt", std::ios::binary);
    std::stringstream report_content;
    report_content << report_file.rdbuf();
    const std::string report = report_content.str();
    std::puts(report.c_str());
    for (const char* expected : {"==== image ====", "command list", "viewport 0.00,0.00 320.00x200.00",
                                 "cibles : [0] T000 320x200 R11G11B10F | profondeur T001 320x200 D32F",
                                 "efface T000", "efface profondeur T001", "0x0 -> 0x4", "==== Present ===="}) {
        if (report.find(expected) == std::string::npos) {
            std::printf("ECHEC : ligne absente du relevé : %s\n", expected);
            return 1;
        }
    }

    // Le journal est écrit à côté de la DLL.
    std::string path = argv[1];
    path = path.substr(0, path.find_last_of("/\\") + 1) + "nier_fsr.log";
    // Écrit par un thread à part : on lui laisse un instant.
    std::string log;
    for (int attempt = 0; attempt < 40; ++attempt) {
        std::ifstream file(path, std::ios::binary);
        std::stringstream content;
        content << file.rdbuf();
        log = content.str();
        if (log.find("Present : première image") != std::string::npos) break;
        Sleep(50);
    }
    std::puts(log.c_str());
    for (const char* expected : {"hooks : D3D12CreateDevice ok, CreateDXGIFactory1 ok", "D3D12CreateDevice : device",
                                 "texture committed", "320x200 format 26", "\"scene_test\"", "texture placed",
                                 "320x200 format 40", "swap chain", "Present : première image"}) {
        if (log.find(expected) == std::string::npos) {
            std::printf("ECHEC : ligne absente du journal : %s\n", expected);
            return 1;
        }
    }
    std::puts("OK");
    return 0;
}
