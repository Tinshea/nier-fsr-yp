// System information, settings and per-second samples for the benchmark results (SPEC_BENCH.md § 9.1, § 11.3).
// Everything here may take time (file hashes, thread enumeration): call it from the sampler thread, never from
// Present.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

#include <string>
#include <vector>

#include "bench/results.h"

namespace bench::system {

// Adapter of `device` (kept for video memory queries). Null: not found.
IDXGIAdapter3* adapter_of(ID3D12Device* device);

// `window` and the back buffer size give the display mode.
SystemInfo collect(IDXGIAdapter3* adapter, HWND window, unsigned width, unsigned height);

// Current settings: menu values, nier_fsr.json as read, render_scale from lodmod.toml.
Settings settings();

struct Memory {
    double local_mb = -1, nonlocal_mb = -1, private_mb = -1;
    // Sensors, from Windows itself (any vendor). < 0: not reported by this driver.
    double gpu_temp_c = -1, gpu_core_mhz = -1, gpu_memory_mhz = -1, gpu_power_percent = -1;
    double cpu_percent = -1;  // whole machine, since the previous call
    double io_read_mb = -1;   // read by the process (files, streaming) since the previous call
};
Memory memory(IDXGIAdapter3* adapter);

// CPU time of every thread of the process, in 100 ns units.
struct ThreadTime {
    unsigned long id;
    std::string name;
    unsigned long long cpu;
};
std::vector<ThreadTime> thread_times();

// Busiest threads between two snapshots, `wall_100ns` apart; at most `count`.
std::vector<ThreadCpu> busiest(const std::vector<ThreadTime>& before, const std::vector<ThreadTime>& after,
                               unsigned long long wall_100ns, size_t count);

std::string sha256_file(const std::wstring& path);  // empty on failure
std::string utf8(const std::wstring& text);

}  // namespace bench::system
