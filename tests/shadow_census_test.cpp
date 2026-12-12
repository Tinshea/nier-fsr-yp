// Le relevé des ombres de bout en bout sur la carte graphique logicielle (WARP) : sommets en mémoire de la carte,
// constantes en mémoire d'envoi, un dessin suivi, puis le fichier relu.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "capture/constants.h"
#include "capture/shadow_census.h"
#include "diag/log.h"
#include "fsr/list_state.h"
#include "fsr/shadow_schedule.h"

#define CHECK(condition)                                                    \
    if (!(condition)) {                                                     \
        std::printf("ligne %d : %s\n", __LINE__, #condition);               \
        return 1;                                                           \
    }

using Microsoft::WRL::ComPtr;
namespace census = capture::shadow_census;

namespace {

ComPtr<ID3D12Resource> make(ID3D12Device* device, D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc,
                            D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    ComPtr<ID3D12Resource> out;
    device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&out));
    return out;
}

D3D12_RESOURCE_DESC buffer(UINT64 size) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}

D3D12_RESOURCE_DESC square(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = desc.Height = 2048;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return desc;
}

}  // namespace

int main() {
    const std::wstring flag = diag::directory() + L"nier_fsr_shadowcensus.flag";
    const std::wstring folder = diag::directory() + L"nier_fsr_bench\\";
    const std::wstring result = folder + L"shadowcensus_essai.txt";
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));

    DeleteFileW(flag.c_str());
    census::on_device(device.Get());
    CHECK(!census::enabled());  // sans drapeau : rien
    std::ofstream(flag).close();
    census::on_device(device.Get());
    DeleteFileW(flag.c_str());
    CHECK(census::enabled());
    CreateDirectoryW(folder.c_str(), nullptr);
    DeleteFileW(result.c_str());

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list))));

    // Sommets puis indices dans un même tampon de la carte, à partir de l'octet 256.
    constexpr UINT64 kSize = 4096;
    const float positions[] = {50, 50, 50, 0, 0, 0, 2, 0, 0, 0, 4, 6};
    const UINT16 indices[] = {9, 9, 0, 1, 2};
    const auto upload = make(device.Get(), D3D12_HEAP_TYPE_UPLOAD, buffer(kSize), D3D12_RESOURCE_STATE_GENERIC_READ);
    const auto mesh = make(device.Get(), D3D12_HEAP_TYPE_DEFAULT, buffer(kSize), D3D12_RESOURCE_STATE_COMMON);
    const auto constants = make(device.Get(), D3D12_HEAP_TYPE_UPLOAD, buffer(kSize), D3D12_RESOURCE_STATE_GENERIC_READ);
    const auto color = make(device.Get(), D3D12_HEAP_TYPE_DEFAULT,
                            square(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                            D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto depth = make(device.Get(), D3D12_HEAP_TYPE_DEFAULT,
                            square(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),
                            D3D12_RESOURCE_STATE_DEPTH_WRITE);
    CHECK(upload && mesh && constants && color && depth);
    unsigned char* bytes = nullptr;
    CHECK(SUCCEEDED(upload->Map(0, nullptr, reinterpret_cast<void**>(&bytes))));
    std::memcpy(bytes + 256, positions, sizeof(positions));
    std::memcpy(bytes + 1024, indices, sizeof(indices));
    list->CopyBufferRegion(mesh.Get(), 0, upload.Get(), 0, kSize);
    CHECK(SUCCEEDED(list->Close()));
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);

    float* values = nullptr;
    CHECK(SUCCEEDED(constants->Map(0, nullptr, reinterpret_cast<void**>(&values))));
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float light[16] = {0.5f, 0, 0, 1, 0, 2, 0, 0, 0, 0, 1, -1, 0, 0, 0, 1};
    std::memcpy(values, identity, sizeof(identity));
    std::memcpy(values + 64, light, sizeof(light));
    float* block = values + 128;
    std::memset(block, 0, shadow_schedule::kFloats * sizeof(float));
    block[0] = 10, block[1] = 20, block[2] = 100, block[3] = 630;
    for (unsigned row = 6; row <= 22; row += 4) block[row * 4 + 3] = 1;
    for (const auto& b : {mesh, constants}) {
        capture::constants::on_buffer(b.Get(), b->GetDesc());
        census::on_buffer(b.Get(), b->GetDesc());
    }

    const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};
    pipeline.InputLayout = {elements, 1};
    census::on_pipeline(&pipeline, pipeline, 0xABCD);

    const D3D12_GPU_VIRTUAL_ADDRESS at = mesh->GetGPUVirtualAddress(), c = constants->GetGPUVirtualAddress();
    const D3D12_VERTEX_BUFFER_VIEW vertices{at + 256, sizeof(positions), 12};
    const D3D12_INDEX_BUFFER_VIEW view{at + 1024, sizeof(indices), DXGI_FORMAT_R16_UINT};
    const auto draw_frame = [&] {
        const void* l = list.Get();
        census::on_list_reset(l);
        list_state::on_reset(l, nullptr);
        census::on_vertex_buffers(l, 0, 1, &vertices);
        census::on_index_buffer(l, &view);
        census::on_targets(l, color.Get(), depth.Get());
        census::on_viewport(l, {1024, 1024, 1024, 1024, 0, 1});  // cascade 3
        list_state::on_cbv(l, list_state::kGraphics, 11, c);
        list_state::on_cbv(l, list_state::kGraphics, 5, c + 256);
        census::on_draw(l, &pipeline, true, 3, 1, 2, 1);
        census::on_targets(l, color.Get(), nullptr);  // autre passe : ne compte pas
        census::on_draw(l, &pipeline, true, 3, 1, 2, 1);
        census::on_cbv(24, c + 512);
        camera::Block camera{};
        camera.view[0] = 7;
        census::on_camera(camera);
    };
    {
        std::ofstream request(folder + L"shadowcensus.txt");
        request << "essai";
    }
    for (int i = 0; i < 400 && GetFileAttributesW(result.c_str()) == INVALID_FILE_ATTRIBUTES; ++i) {
        draw_frame();
        census::on_present(queue.Get());
        Sleep(10);
    }
    std::ifstream file(result);
    CHECK(file);
    std::string line, draw;
    unsigned draws = 0;
    bool block_seen = false, view_seen = false, light_seen = false, ended = false;
    while (std::getline(file, line)) {
        if (line.rfind("draw ", 0) == 0) ++draws, draw = line;
        block_seen = block_seen || line.rfind("block 10 20 100 630", 0) == 0;
        view_seen = view_seen || line.rfind("view 7 0", 0) == 0;
        light_seen = light_seen || line.rfind("light 3 0.5 0 0 1 0 2", 0) == 0;
        ended = line == "end";
    }
    file.close();
    DeleteFileW(result.c_str());
    CHECK(draws == 1 && block_seen && view_seen && light_seen && ended);
    std::istringstream words(draw);
    std::string word, print, kind, key;
    unsigned cascade = 9, count = 0, instances = 0;
    float box[12] = {};
    words >> word >> cascade >> print >> kind >> count >> instances >> key;
    for (float& v : box) CHECK(words >> v);
    CHECK(cascade == 3 && print == "000000000000abcd" && kind == "s" && count == 3 && instances == 1);
    const float expected[6] = {1, 2, 0, 8, -1, 5};
    for (int i = 0; i < 6; ++i) CHECK(box[i] == expected[i] && box[i + 6] == expected[i]);
    std::printf("ok\n");
    return 0;
}
