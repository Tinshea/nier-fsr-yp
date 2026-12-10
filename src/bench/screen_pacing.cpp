#include "bench/screen_pacing.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "diag/log.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace bench::screen_pacing {
namespace {

std::mutex g_mutex;
std::vector<LONGLONG> g_times;
std::atomic<bool> g_recording{false};
double g_qpc_per_ms = 0;

void note() {
    if (!g_recording.load(std::memory_order_relaxed)) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const std::lock_guard lock(g_mutex);
    if (g_times.size() < 200000) g_times.push_back(now.QuadPart);
}

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

// A real Present that blocks this long is written to the log, with the time of day (freeze research, b4_s48).
constexpr double kBlockedLogMs = 100;

LONGLONG now_qpc() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

void blocked(LONGLONG before, HRESULT result) {
    const double ms = static_cast<double>(now_qpc() - before) / g_qpc_per_ms;
    if (ms >= kBlockedLogMs) {
        diag::log("bench: Present of the real swap chain blocked %.0f ms (result 0x%08lx)", ms,
                  static_cast<unsigned long>(result));
    }
}

HRESULT STDMETHODCALLTYPE present_hook(IDXGISwapChain* chain, UINT interval, UINT flags) {
    if ((flags & DXGI_PRESENT_TEST) == 0) note();
    const LONGLONG before = now_qpc();
    const HRESULT result = hooks::original_of<PresentFn>(chain, hooks::slot::kSwapChainPresent)(chain, interval, flags);
    blocked(before, result);
    return result;
}

HRESULT STDMETHODCALLTYPE present1_hook(IDXGISwapChain1* chain, UINT interval, UINT flags,
                                        const DXGI_PRESENT_PARAMETERS* parameters) {
    if ((flags & DXGI_PRESENT_TEST) == 0) note();
    const LONGLONG before = now_qpc();
    const HRESULT result =
        hooks::original_of<Present1Fn>(chain, hooks::slot::kSwapChainPresent1)(chain, interval, flags, parameters);
    blocked(before, result);
    return result;
}

}  // namespace

void on_real_chain(IDXGISwapChain1* chain) {
    if (!chain) return;
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    g_qpc_per_ms = static_cast<double>(frequency.QuadPart) / 1000.0;
    // The game's own swap chain hooks share this vtable only without frame generation, and then this is not called;
    // if the slot is already taken anyway, leave it alone.
    if (hooks::vtable_original(chain, hooks::slot::kSwapChainPresent) ||
        hooks::vtable_original(chain, hooks::slot::kSwapChainPresent1)) {
        diag::log("bench: screen pacing not measured, the real swap chain is already hooked");
        return;
    }
    hooks::patch_vtable(chain, hooks::slot::kSwapChainPresent, reinterpret_cast<void*>(&present_hook));
    hooks::patch_vtable(chain, hooks::slot::kSwapChainPresent1, reinterpret_cast<void*>(&present1_hook));
    diag::log("bench: screen pacing measured on the real swap chain %p", static_cast<void*>(chain));
}

void start() {
    const std::lock_guard lock(g_mutex);
    g_times.clear();
    g_recording = true;
}

std::vector<double> take() {
    std::vector<double> out;
    const std::lock_guard lock(g_mutex);
    g_recording = false;
    for (size_t i = 1; i < g_times.size(); ++i) {
        out.push_back(static_cast<double>(g_times[i] - g_times[i - 1]) / g_qpc_per_ms);
    }
    g_times.clear();
    return out;
}

}  // namespace bench::screen_pacing
