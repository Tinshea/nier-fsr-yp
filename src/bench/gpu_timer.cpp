#include "bench/gpu_timer.h"

#include <atomic>
#include <mutex>

#include "diag/log.h"

namespace bench::gpu_timer {
namespace {

constexpr unsigned kRing = 16;  // frames in flight that can be measured

struct Slot {
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* start = nullptr;  // EndQuery(2k)
    ID3D12GraphicsCommandList* end = nullptr;    // EndQuery(2k+1) + resolve
    UINT64 fence_value = 0;
    bool started = false;
    bool pending = false;  // submitted, not read back yet
    unsigned long long frame = 0;
};

std::atomic<bool> g_active{false};
std::atomic<ID3D12CommandQueue*> g_queue{nullptr};
std::mutex g_mutex;
bool g_created = false;
bool g_failed = false;
ID3D12QueryHeap* g_heap = nullptr;
ID3D12Resource* g_readback = nullptr;
ID3D12Fence* g_fence = nullptr;
UINT64 g_fence_value = 0;
UINT64 g_frequency = 0;
Slot g_slots[kRing];
unsigned g_current = 0;
std::vector<std::pair<unsigned long long, double>> g_ready;
thread_local bool t_inside = false;  // our own ExecuteCommandLists comes back through the hook

template <typename T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

bool create(ID3D12CommandQueue* queue) {
    const D3D12_COMMAND_QUEUE_DESC qdesc = queue->GetDesc();
    if (qdesc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT && qdesc.Type != D3D12_COMMAND_LIST_TYPE_COMPUTE) {
        diag::log("bench: GPU timer unavailable: queue type %d", static_cast<int>(qdesc.Type));
        return false;
    }
    ID3D12Device* device = nullptr;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))) || FAILED(queue->GetTimestampFrequency(&g_frequency)) ||
        g_frequency == 0) {
        release(device);
        diag::log("bench: GPU timer unavailable: no device or timestamp frequency");
        return false;
    }
    bool ok = true;
    const D3D12_QUERY_HEAP_DESC hdesc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * kRing, 0};
    ok = ok && SUCCEEDED(device->CreateQueryHeap(&hdesc, IID_PPV_ARGS(&g_heap)));
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rdesc{};
    rdesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rdesc.Width = 2 * kRing * sizeof(UINT64);
    rdesc.Height = 1;
    rdesc.DepthOrArraySize = 1;
    rdesc.MipLevels = 1;
    rdesc.SampleDesc.Count = 1;
    rdesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ok = ok && SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rdesc,
                                                         D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                         IID_PPV_ARGS(&g_readback)));
    ok = ok && SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)));
    // The lists are recorded once and executed again and again: a slot is reused only after its fence passed.
    for (UINT k = 0; ok && k < kRing; ++k) {
        Slot& s = g_slots[k];
        ok = SUCCEEDED(device->CreateCommandAllocator(qdesc.Type, IID_PPV_ARGS(&s.allocator))) &&
             SUCCEEDED(device->CreateCommandList(0, qdesc.Type, s.allocator, nullptr, IID_PPV_ARGS(&s.start)));
        if (ok) {
            s.start->EndQuery(g_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * k);
            ok = SUCCEEDED(s.start->Close()) &&
                 SUCCEEDED(device->CreateCommandList(0, qdesc.Type, s.allocator, nullptr, IID_PPV_ARGS(&s.end)));
        }
        if (ok) {
            s.end->EndQuery(g_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * k + 1);
            s.end->ResolveQueryData(g_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * k, 2, g_readback, 2 * k * sizeof(UINT64));
            ok = SUCCEEDED(s.end->Close());
        }
    }
    release(device);
    if (!ok) {
        diag::log("bench: GPU timer unavailable: resource creation failed");
        for (Slot& s : g_slots) {
            release(s.start);
            release(s.end);
            release(s.allocator);
        }
        release(g_heap);
        release(g_readback);
        release(g_fence);
        return false;
    }
    diag::log("bench: GPU timer ready (queue %p, %llu ticks/s)", static_cast<void*>(queue), g_frequency);
    return true;
}

void execute(ID3D12GraphicsCommandList* list) {
    ID3D12CommandList* lists[] = {list};
    t_inside = true;
    g_queue.load()->ExecuteCommandLists(1, lists);
    t_inside = false;
}

// Called with g_mutex held.
void collect() {
    const UINT64 done = g_fence->GetCompletedValue();
    for (UINT k = 0; k < kRing; ++k) {
        Slot& s = g_slots[k];
        if (!s.pending || s.fence_value > done) {
            continue;
        }
        s.pending = false;
        const D3D12_RANGE range{2 * k * sizeof(UINT64), (2 * k + 2) * sizeof(UINT64)};
        void* data = nullptr;
        if (FAILED(g_readback->Map(0, &range, &data))) {
            continue;
        }
        const UINT64* stamps = static_cast<const UINT64*>(data) + 2 * k;
        const UINT64 begin = stamps[0], end = stamps[1];
        const D3D12_RANGE nothing{0, 0};
        g_readback->Unmap(0, &nothing);
        if (end > begin) {
            const double ms = 1000.0 * static_cast<double>(end - begin) / static_cast<double>(g_frequency);
            if (ms < 1000.0) {
                g_ready.emplace_back(s.frame, ms);
            }
        }
    }
}

}  // namespace

bool start(ID3D12CommandQueue* queue) {
    if (!queue) {
        return false;
    }
    const std::lock_guard lock(g_mutex);
    if (!g_created) {
        g_created = true;
        g_failed = !create(queue);
    }
    if (g_failed) {
        return false;
    }
    for (Slot& s : g_slots) {
        s.started = false;
    }
    g_ready.clear();
    g_queue = queue;
    g_active = true;
    return true;
}

void stop() {
    g_active = false;
}

void on_execute(ID3D12CommandQueue* queue) {
    if (!g_active.load(std::memory_order_relaxed) || t_inside || queue != g_queue.load(std::memory_order_relaxed)) {
        return;
    }
    const std::lock_guard lock(g_mutex);
    Slot& s = g_slots[g_current];
    if (s.started || s.pending || !g_active) {
        return;  // already started for this frame, or the slot is still in flight (then this frame is not measured)
    }
    s.started = true;
    execute(s.start);
}

void on_present(unsigned long long frame) {
    if (!g_active.load(std::memory_order_relaxed) || t_inside) {
        return;
    }
    const std::lock_guard lock(g_mutex);
    Slot& s = g_slots[g_current];
    if (s.started) {
        execute(s.end);
        g_queue.load()->Signal(g_fence, ++g_fence_value);
        s.fence_value = g_fence_value;
        s.started = false;
        s.pending = true;
        s.frame = frame;
        g_current = (g_current + 1) % kRing;
    }
    collect();
}

void take(std::vector<std::pair<unsigned long long, double>>& out) {
    const std::lock_guard lock(g_mutex);
    out.insert(out.end(), g_ready.begin(), g_ready.end());
    g_ready.clear();
}

}  // namespace bench::gpu_timer
