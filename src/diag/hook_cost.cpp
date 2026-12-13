#include "diag/hook_cost.h"

#include <atomic>
#include <mutex>
#include <vector>

namespace diag::hook_cost {
namespace {

constexpr unsigned kSampleEvery = 64;

struct PerThread {
    std::atomic<unsigned long long> calls{0};
    std::atomic<long long> ticks{0};
    unsigned counter = 0;
};

std::mutex g_mutex;
std::vector<PerThread*> g_threads;  // never freed: one small block per thread that ever called a hook

PerThread& create() {
    auto* p = new PerThread;
    const std::lock_guard lock(g_mutex);
    g_threads.push_back(p);
    return *p;
}

// A plain pointer: no initialisation check on each call.
thread_local PerThread* t_mine = nullptr;

PerThread& mine() {
    if (!t_mine) t_mine = &create();
    return *t_mine;
}

double qpc_per_ms() {
    static const double value = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart) / 1000.0;
    }();
    return value;
}

}  // namespace

Scope::Scope() {
    PerThread& t = mine();
    t.calls.store(t.calls.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (++t.counter % kSampleEvery == 0) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        start_ = now.QuadPart;
        timing_ = true;
    }
}

void Scope::stop() {
    if (!timing_) return;
    timing_ = false;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    PerThread& t = mine();
    t.ticks.store(t.ticks.load(std::memory_order_relaxed) + (now.QuadPart - start_), std::memory_order_relaxed);
}

Totals take() {
    Totals out;
    long long ticks = 0;
    const std::lock_guard lock(g_mutex);
    for (PerThread* t : g_threads) {
        out.calls += t->calls.exchange(0, std::memory_order_relaxed);
        ticks += t->ticks.exchange(0, std::memory_order_relaxed);
    }
    out.sampled_ms = static_cast<double>(ticks) * kSampleEvery / qpc_per_ms();
    return out;
}

}  // namespace diag::hook_cost
