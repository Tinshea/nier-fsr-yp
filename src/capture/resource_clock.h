// Time the game spends creating graphics memory: committed resources (memory of their own), placed resources (inside
// a heap the game made before) and heaps (benchmark, stall research). Any thread.
#pragma once

#include <atomic>
#include <cstdint>

namespace capture::resource_clock {

struct Kind {
    std::atomic<uint64_t> created{0};  // since the game started
    std::atomic<uint64_t> ticks{0};    // QueryPerformanceCounter ticks spent in the call
    std::atomic<uint64_t> bytes{0};    // heaps only: requested size
};

inline Kind committed;
inline Kind placed;
inline Kind heaps;

// All kinds together (stall sampler).
inline std::atomic<uint64_t> created{0};
inline std::atomic<uint64_t> ticks{0};

// Ask Direct3D not to fill new memory with zeros (D3D12_HEAP_FLAG_CREATE_NOT_ZEROED), set from the Present thread
// while nier_fsr_notzero.flag exists. Trial only (notes/bench/b4.md).
inline std::atomic<bool> not_zeroed{false};

inline void add(Kind& kind, uint64_t elapsed, uint64_t size = 0) {
    kind.created.fetch_add(1, std::memory_order_relaxed);
    kind.ticks.fetch_add(elapsed, std::memory_order_relaxed);
    kind.bytes.fetch_add(size, std::memory_order_relaxed);
    created.fetch_add(1, std::memory_order_relaxed);
    ticks.fetch_add(elapsed, std::memory_order_relaxed);
}

}  // namespace capture::resource_clock
