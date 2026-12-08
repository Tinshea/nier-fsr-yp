// Benchmark (B1), outside the game: the real metrics module on a real GPU queue. A fake game submits GPU work and
// "presents" every few milliseconds; command.json starts segments; the results file is checked.
#include <windows.h>
#include <timeapi.h>

#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <string>

#include "bench/json.h"
#include "bench/metrics.h"
#include "diag/log.h"
#include "menu/menu.h"

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);      \
            return 1;                                                       \
        }                                                                   \
    } while (false)

namespace {

std::string read(const std::wstring& path) {
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") == 0 && f) {
        char buffer[65536];
        size_t n;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) text.append(buffer, n);
        std::fclose(f);
    }
    return text;
}

void write(const std::wstring& path, const std::string& text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
}

void remove_tree(const std::wstring& dir) {
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = dir + L"\\" + name;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(path);
            else DeleteFileW(path.c_str());
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

struct Gpu {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Resource* target = nullptr;
    ID3D12DescriptorHeap* rtv = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 value = 0;
    HANDLE event = nullptr;

    bool create() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)))) return false;
        if (FAILED(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)))) return false;
        if (FAILED(device->CreateCommandList(0, q.Type, allocator, nullptr, IID_PPV_ARGS(&list)))) return false;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 4096;
        desc.Height = 4096;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                   nullptr, IID_PPV_ARGS(&target)))) return false;
        D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&rtv)))) return false;
        device->CreateRenderTargetView(target, nullptr, rtv->GetCPUDescriptorHandleForHeapStart());
        // A few full clears: measurable GPU work for each "frame".
        const float color[4] = {0.2f, 0.4f, 0.6f, 1.0f};
        for (int i = 0; i < 8; ++i) list->ClearRenderTargetView(rtv->GetCPUDescriptorHandleForHeapStart(), color, 0, nullptr);
        if (FAILED(list->Close())) return false;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return true;
    }

    // One fake game frame: submit (through the benchmark hook first), then wait for the GPU.
    void frame() {
        bench::metrics::on_execute(queue);
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++value);
        if (fence->GetCompletedValue() < value) {
            fence->SetEventOnCompletion(value, event);
            WaitForSingleObject(event, 5000);
        }
    }
};

// Presents every `sleep_ms` until status.json says `until` (or `seconds` pass). Returns the final status.
bench::json::Value run_until(Gpu& gpu, const std::wstring& dir, const char* until, double seconds, DWORD sleep_ms,
                             const char* run_id = nullptr) {
    const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(seconds * 1000);
    bench::json::Value status;
    while (GetTickCount64() < end) {
        gpu.frame();
        bench::metrics::on_present();
        Sleep(sleep_ms);
        if (bench::json::parse(read(dir + L"status.json"), status) && status.find("state") &&
            status.find("state")->string == until &&
            (!run_id || (status.find("run_id") && status.find("run_id")->string == run_id))) {
            return status;
        }
    }
    return status;
}

}  // namespace

int main() {
    timeBeginPeriod(1);  // Sleep(3) and Sleep(16) close to their value: about 200 and 60 frames per second
    diag::open_log();
    const std::wstring dir = diag::directory() + L"nier_fsr_bench\\";
    remove_tree(diag::directory() + L"nier_fsr_bench");
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring settings = diag::directory() + L"bench_metrics_test_settings.json";
    write(settings, "{\"fsr\": true, \"upscaler\": \"3.1\", \"mode\": \"quality\", \"sharpness\": \"50\"}");
    menu::set_store(settings);
    menu::refresh();

    Gpu gpu;
    CHECK(gpu.create());
    bench::metrics::on_swap_chain(gpu.queue, nullptr);

    // 1. Unknown key: refused, nothing recorded.
    write(dir + L"command.json", R"({"command": "segment", "run_id": "bad", "duraton_s": 2})");
    auto status = run_until(gpu, dir, "error", 3, 5);
    CHECK(status.find("code") && status.find("code")->string == "E_CONFIG_KEY");
    CHECK(GetFileAttributesW((dir + L"command.json").c_str()) == INVALID_FILE_ATTRIBUTES);

    // 2. A 1.5 s segment (0.5 s warm-up) without waiting for the cap.
    write(dir + L"command.json", R"({"command": "segment", "run_id": "metrics_test", "scene": "test",
        "name": "clears", "duration_s": 1.5, "warmup_s": 0.5, "wait_uncapped": false})");
    status = run_until(gpu, dir, "done", 15, 5, "metrics_test");
    CHECK(status.find("state")->string == "done");
    CHECK(status.find("result")->string == "results\\metrics_test.json");
    bench::json::Value run;
    std::string error;
    CHECK(bench::json::parse(read(dir + L"results\\metrics_test.json"), run, &error));
    const auto& seg = run.find("scenes")->array[0].find("segments")->array[0];
    const double frames = seg.find("frames_rendered")->number;
    std::printf("segment: %.0f frames in %.2f s, %.1f FPS, GPU %s ms\n", frames, seg.find("seconds")->number,
                seg.find("fps_rendered")->find("mean")->number,
                seg.find("gpu_ms")->type == bench::json::Value::Type::Object
                    ? std::to_string(seg.find("gpu_ms")->find("mean")->number).c_str() : "none");
    CHECK(frames > 50);
    CHECK(seg.find("seconds")->number >= 1.4 && seg.find("seconds")->number < 2.0);
    CHECK(seg.find("uncap")->string == "not_waited");
    CHECK(seg.find("gpu_ms")->type == bench::json::Value::Type::Object);
    CHECK(seg.find("gpu_ms")->find("count")->number > frames * 0.8);
    CHECK(seg.find("gpu_ms")->find("mean")->number > 0.0);
    CHECK(seg.find("vram_mb")->find("peak")->type == bench::json::Value::Type::Number);
    CHECK(!run.find("system")->find("gpu")->string.empty());
    CHECK(run.find("system")->find("nier_fsr_sha256")->string.size() == 64);
    CHECK(run.find("settings")->find("nier_fsr")->find("upscaler")->string == "3.1");
    CHECK(run.find("settings")->find("nier_fsr")->find("mode")->string == "quality");
    CHECK(run.find("settings")->find("nier_fsr_file")->find("sharpness")->string == "50");

    // 3. Waiting for the end of the 60 FPS cap: about 200 presents per second is "uncapped" after 3 s.
    write(dir + L"command.json", R"({"command": "segment", "run_id": "metrics_uncap", "name": "uncap",
        "duration_s": 1, "warmup_s": 0, "uncap_timeout_s": 20})");
    status = run_until(gpu, dir, "done", 30, 3, "metrics_uncap");
    CHECK(status.find("state")->string == "done");
    CHECK(bench::json::parse(read(dir + L"results\\metrics_uncap.json"), run, &error));
    const auto& u = run.find("scenes")->array[0].find("segments")->array[0];
    CHECK(u.find("uncap")->string == "detected");
    CHECK(u.find("waited_uncap_s")->number >= 2.9 && u.find("waited_uncap_s")->number < 10);

    // 4. A capped game (about 60 presents per second) times out, and abort stops a segment.
    write(dir + L"command.json", R"({"command": "segment", "run_id": "metrics_abort", "name": "abort",
        "duration_s": 60, "warmup_s": 0, "uncap_timeout_s": 1})");
    status = run_until(gpu, dir, "recording", 10, 16, "metrics_abort");
    CHECK(status.find("state")->string == "recording");
    write(dir + L"command.json", R"({"command": "abort"})");
    status = run_until(gpu, dir, "aborted", 10, 16, "metrics_abort");
    CHECK(status.find("state")->string == "aborted" && status.find("code")->string == "E_ABORTED");
    CHECK(bench::json::parse(read(dir + L"results\\metrics_abort.json"), run, &error));
    CHECK(run.find("aborted")->find("code")->string == "E_ABORTED");
    CHECK(run.find("scenes")->array[0].find("segments")->array[0].find("uncap")->string == "timeout");

    // History: one line per written segment.
    bench::json::Value history;
    CHECK(bench::json::parse(read(dir + L"history.json"), history, &error));
    CHECK(history.array.size() == 3);

    std::printf("bench metrics: ok\n");
    return 0;
}
