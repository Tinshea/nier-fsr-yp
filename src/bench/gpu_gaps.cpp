#include "bench/gpu_gaps.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "diag/file_watch.h"
#include "diag/log.h"
#include "fsr/list_state.h"

namespace bench::gpu_gaps {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kSlots = 512;  // submissions in flight on one queue
constexpr unsigned kDrain = 30;  // frames left for the card to finish the last ones

struct Row {
    unsigned frame = 0;
    int queue = 0;
    int type = 0;
    UINT lists = 0;
    DWORD thread = 0;
    double submitted = 0, start = 0, end = 0;
};

struct Queue {
    int number = 0;
    int type = 0;
    bool usable = false;
    UINT64 frequency = 0, gpu_at = 0, cpu_at = 0;
    ComPtr<ID3D12QueryHeap> heap;
    ComPtr<ID3D12Resource> readback;
    UINT64* stamps = nullptr;  // set to 0 before use: a value means the card has been there
    ComPtr<ID3D12CommandAllocator> allocator;
    std::vector<ComPtr<ID3D12GraphicsCommandList>> before, after;
    std::vector<Row> rows = std::vector<Row>(kSlots);
    std::vector<bool> used = std::vector<bool>(kSlots);
    UINT next = 0;
};

std::atomic<bool> g_running{false};
std::mutex g_mutex;  // everything below
std::map<ID3D12CommandQueue*, std::unique_ptr<Queue>> g_queues;
std::vector<Row> g_rows;
std::vector<std::pair<unsigned, double>> g_presents;
unsigned g_frame = 0, g_frames = 0, g_missed = 0;
double g_ticks = 1;  // processor ticks per microsecond
double g_origin = 0;

double now_us() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / g_ticks;
}

std::unique_ptr<Queue> make_queue(ID3D12CommandQueue* queue) {
    auto out = std::make_unique<Queue>();
    out->number = static_cast<int>(g_queues.size());
    const D3D12_COMMAND_LIST_TYPE type = queue->GetDesc().Type;
    out->type = static_cast<int>(type);
    if (type != D3D12_COMMAND_LIST_TYPE_DIRECT && type != D3D12_COMMAND_LIST_TYPE_COMPUTE) return out;
    ComPtr<ID3D12Device> device;
    D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * kSlots, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = 2 * kSlots * sizeof(UINT64);
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))) || FAILED(queue->GetTimestampFrequency(&out->frequency)) ||
        FAILED(queue->GetClockCalibration(&out->gpu_at, &out->cpu_at)) || !out->frequency ||
        FAILED(device->CreateQueryHeap(&queries, IID_PPV_ARGS(&out->heap))) ||
        FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&out->readback))) ||
        FAILED(out->readback->Map(0, nullptr, reinterpret_cast<void**>(&out->stamps))) ||
        FAILED(device->CreateCommandAllocator(type, IID_PPV_ARGS(&out->allocator)))) {
        return out;
    }
    const auto record = [&](ComPtr<ID3D12GraphicsCommandList>& list, UINT slot, bool last) {
        if (FAILED(device->CreateCommandList(0, type, out->allocator.Get(), nullptr, IID_PPV_ARGS(&list)))) return false;
        list->EndQuery(out->heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * slot + (last ? 1 : 0));
        if (last) {
            list->ResolveQueryData(out->heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * slot, 2, out->readback.Get(),
                                   2 * slot * sizeof(UINT64));
        }
        return SUCCEEDED(list->Close());
    };
    out->before.resize(kSlots);
    out->after.resize(kSlots);
    for (UINT i = 0; i < kSlots; ++i) {
        if (!record(out->before[i], i, false) || !record(out->after[i], i, true)) return out;
    }
    out->usable = true;
    return out;
}

// g_mutex held. Keeps the finished submission of a slot and frees it. False: the card is not done with it.
bool harvest(Queue& q, UINT slot) {
    if (!q.used[slot]) return true;
    volatile UINT64* const stamps = q.stamps + 2 * slot;
    const UINT64 start = stamps[0], end = stamps[1];
    if (!start || !end) return false;
    const auto microseconds = [&](UINT64 gpu) {
        const double since = static_cast<double>(static_cast<INT64>(gpu - q.gpu_at)) * 1e6;
        return static_cast<double>(q.cpu_at) / g_ticks + since / static_cast<double>(q.frequency);
    };
    Row& row = q.rows[slot];
    row.start = microseconds(start);
    row.end = microseconds(end);
    g_rows.push_back(row);
    q.used[slot] = false;
    return true;
}

std::wstring folder() { return diag::directory() + L"nier_fsr_bench\\"; }

// g_mutex held.
void finish() {
    for (auto& [queue, q] : g_queues) {
        if (!q->usable) continue;
        for (UINT i = 0; i < kSlots; ++i) {
            if (!harvest(*q, i)) ++g_missed;
        }
    }
    FILE* file = nullptr;
    if (_wfopen_s(&file, (folder() + L"gaps_result.csv").c_str(), L"w") == 0 && file) {
        for (const auto& [frame, time] : g_presents) std::fprintf(file, "P,%u,%.1f\n", frame, time - g_origin);
        for (const Row& r : g_rows) {
            std::fprintf(file, "S,%u,%d,%d,%u,%lu,%.1f,%.1f,%.1f\n", r.frame, r.queue, r.type, r.lists, r.thread,
                         r.submitted - g_origin, r.start - g_origin, r.end - g_origin);
        }
        std::fclose(file);
    }
    diag::log("bench: GPU gaps: %u frames, %zu submissions on %zu queues, %u not measured", g_frames, g_rows.size(),
              g_queues.size(), g_missed);
    // The lists of a submission the card has not finished must stay: everything is kept for the next request.
    g_rows.clear();
    g_presents.clear();
}

unsigned read_request() {
    static const std::wstring path = folder() + L"gaps.txt";
    static unsigned calls = 0;
    if (++calls % 30 != 0 || !diag::file_watch::exists(path)) return 0;
    unsigned frames = 0;
    {
        std::ifstream file(path);
        file >> frames;
    }
    return DeleteFileW(path.c_str()) ? frames : 0;  // already taken: the watcher answers a little late
}

}  // namespace

bool running() { return g_running.load(std::memory_order_relaxed); }

void on_execute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists, const Submit& submit) {
    if (!running() || !queue || !lists || !count) {
        submit(count, lists);
        return;
    }
    std::vector<ID3D12CommandList*> all;
    {
        const std::lock_guard lock(g_mutex);
        std::unique_ptr<Queue>& found = g_queues[queue];
        if (!found) {
            const list_state::Ours ours;
            queue->AddRef();  // research only: the address must keep meaning this queue
            found = make_queue(queue);
        }
        Queue& q = *found;
        if (g_frame < g_frames) {
            const UINT slot = q.next;
            if (!q.usable || !harvest(q, slot)) {
                ++g_missed;
            } else {
                q.next = (slot + 1) % kSlots;
                q.used[slot] = true;
                q.stamps[2 * slot] = q.stamps[2 * slot + 1] = 0;
                q.rows[slot] = {g_frame, q.number, q.type, count, GetCurrentThreadId(), now_us(), 0, 0};
                all.reserve(count + 2);
                all.push_back(q.before[slot].Get());
                all.insert(all.end(), lists, lists + count);
                all.push_back(q.after[slot].Get());
            }
        }
    }
    if (all.empty()) {
        submit(count, lists);
    } else {
        submit(static_cast<UINT>(all.size()), all.data());
    }
}

void on_present() {
    if (!running()) {
        const unsigned frames = read_request();
        if (!frames) return;
        const std::lock_guard lock(g_mutex);
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        g_ticks = static_cast<double>(frequency.QuadPart) / 1e6;
        g_origin = now_us();
        g_frame = g_missed = 0;
        g_frames = frames;
        for (auto& [queue, q] : g_queues) {  // what an earlier request left behind
            for (UINT i = 0; q->usable && i < kSlots; ++i) harvest(*q, i);
            if (q->usable) queue->GetClockCalibration(&q->gpu_at, &q->cpu_at);
        }
        g_rows.clear();
        g_running = true;
        diag::log("bench: GPU gaps: measuring %u frames", frames);
        return;
    }
    const std::lock_guard lock(g_mutex);
    if (g_frame < g_frames) g_presents.emplace_back(g_frame, now_us());
    if (++g_frame >= g_frames + kDrain) {
        finish();
        g_running = false;
    }
}

}  // namespace bench::gpu_gaps
