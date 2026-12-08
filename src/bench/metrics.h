// Benchmark measurements inside the game (SPEC_BENCH.md § 9.1-9.4), phase B1: one segment at a time, started by
// the development command file <plugins>/nier_fsr_bench/command.json (§ 11.1):
//
//   {"command": "segment", "run_id": "b1_park_1", "scene": "park_fireworks", "name": "fireworks_static",
//    "duration_s": 30, "warmup_s": 10, "wait_uncapped": true, "uncap_timeout_s": 240}
//   {"command": "abort"}
//
// The plugin deletes the command file when it takes it, reports progress in nier_fsr_bench/status.json and writes
// nier_fsr_bench/results/<run_id>.json (schema 1) plus a line in nier_fsr_bench/history.json.
//
// Cost outside a segment: one QueryPerformanceCounter per Present, a file check every 30 Presents, one atomic load
// per ExecuteCommandLists. Statistics, hashes and file writes run on separate threads.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace bench::metrics {

// The game's swap chain and its queue (after creation and after each resize).
void on_swap_chain(ID3D12CommandQueue* queue, IDXGISwapChain* chain);
// Each game Present, before the real one (not for DXGI_PRESENT_TEST).
void on_present();
// Each ExecuteCommandLists on any queue, before the real one.
void on_execute(ID3D12CommandQueue* queue);

}  // namespace bench::metrics
