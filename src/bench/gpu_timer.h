// GPU time per frame (SPEC_BENCH.md § 9.1): a timestamp on the game's queue before its first command list after a
// Present, another just before the next Present. Read back a few frames later through a fence.
//
// Only active during a measured segment: outside, on_execute() and on_present() cost one atomic load.
// The value includes idle gaps inside the frame (the GPU waiting for the CPU to submit), so it is "GPU time from
// first submission to Present", close to GPU busy time when the GPU is the bottleneck.
#pragma once

#include <d3d12.h>

#include <utility>
#include <vector>

namespace bench::gpu_timer {

// Creates the resources on first use and starts measuring on `queue`. False: not available (logged once).
bool start(ID3D12CommandQueue* queue);
void stop();

// Hooked ExecuteCommandLists, before the game's lists are submitted. Any queue: others are ignored.
void on_execute(ID3D12CommandQueue* queue);
// Before the game's Present. `frame` identifies the frame being presented, returned by take().
void on_present(unsigned long long frame);
// (frame, GPU ms) pairs that became available since the last call.
void take(std::vector<std::pair<unsigned long long, double>>& out);

}  // namespace bench::gpu_timer
