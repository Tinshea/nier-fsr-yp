// What the plugin's command-list hooks cost the game's threads (notes/bench/b4.md, "The plugin's own CPU cost").
// Every hook counts its calls; one call in 64 per thread is timed, from the hook's entry to the moment it hands the
// call to the driver (the driver's own time is the game's, not ours). The estimate per frame is the sampled time
// times 64. Cost: one thread-local increment per call, two QueryPerformanceCounter reads per 64 calls.
#pragma once

#include <windows.h>

namespace diag::hook_cost {

class Scope {
public:
    Scope();
    ~Scope() { stop(); }
    // The hook is about to call the original function.
    void stop();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    LONGLONG start_ = 0;
    bool timing_ = false;
};

struct Totals {
    unsigned long long calls = 0;
    double sampled_ms = 0;  // already multiplied by the sampling rate
};

// Totals since the last call, summed over all threads.
Totals take();

}  // namespace diag::hook_cost
