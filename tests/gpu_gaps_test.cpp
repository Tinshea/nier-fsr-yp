// bench/gpu_gaps on the software adapter: two submissions a frame with a pause between them, from a request file to the
// result. The pause must show as idle time, and every submission must reach the queue exactly once.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "bench/gpu_gaps.h"
#include "diag/log.h"

#define CHECK(condition)                                      \
    if (!(condition)) {                                       \
        std::printf("line %d: %s\n", __LINE__, #condition);   \
        return 1;                                             \
    }

using Microsoft::WRL::ComPtr;

int main() {
    diag::open_log();
    const std::wstring folder = diag::directory() + L"nier_fsr_bench\\";
    CreateDirectoryW(folder.c_str(), nullptr);
    DeleteFileW((folder + L"gaps_result.csv").c_str());
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
    CHECK(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    D3D12_COMMAND_QUEUE_DESC desc{};
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, desc.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(list->Close()));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    unsigned submitted = 0, extra = 0;
    UINT64 value = 0;
    const auto execute = [&] {
        ID3D12CommandList* lists[] = {list.Get()};
        bench::gpu_gaps::on_execute(queue.Get(), 1, lists, [&](UINT count, ID3D12CommandList* const* all) {
            ++submitted;
            extra += count == 3 && all[1] == list.Get();
            queue->ExecuteCommandLists(count, all);
        });
        queue->Signal(fence.Get(), ++value);
        fence->SetEventOnCompletion(value, nullptr);  // waits
    };
    const auto frame = [&] {
        execute();
        Sleep(5);
        execute();
        bench::gpu_gaps::on_present();
    };
    frame();
    CHECK(submitted == 2 && extra == 0 && !bench::gpu_gaps::running());
    {
        std::ofstream request(folder + L"gaps.txt");
        request << 40;
    }
    for (int i = 0; i < 4000 && !bench::gpu_gaps::running(); ++i) frame();
    CHECK(bench::gpu_gaps::running());
    submitted = extra = 0;
    unsigned frames = 0;
    for (; frames < 1000 && bench::gpu_gaps::running(); ++frames) frame();
    CHECK(frames == 70 && submitted == 140 && extra == 80);

    std::ifstream result(folder + L"gaps_result.csv");
    std::map<int, std::vector<std::pair<double, double>>> work;
    unsigned presents = 0;
    for (std::string line; std::getline(result, line);) {
        unsigned of = 0, lists = 0;
        int number = 0, type = 0;
        unsigned long thread = 0;
        double at = 0, start = 0, end = 0;
        presents += line[0] == 'P';
        if (sscanf_s(line.c_str(), "S,%u,%d,%d,%u,%lu,%lf,%lf,%lf", &of, &number, &type, &lists, &thread, &at, &start,
                     &end) == 8) {
            CHECK(lists == 1 && type == 0 && thread == GetCurrentThreadId() && end >= start);
            CHECK(start >= at - 200 && start < at + 100000);  // the card's clock, brought to the processor's
            work[static_cast<int>(of)].push_back({start, end});
        }
    }
    CHECK(presents == 40 && work.size() == 40);
    for (const auto& [of, two] : work) {
        CHECK(two.size() == 2);
        const double gap = (two[0].first < two[1].first ? two[1].first - two[0].second : two[0].first - two[1].second);
        CHECK(gap > 4000);
    }
    std::printf("ok\n");
    return 0;
}
