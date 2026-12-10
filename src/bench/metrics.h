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

#include <functional>
#include <string>

#include "bench/results.h"

namespace bench::metrics {

// The game's swap chain and its queue (after creation and after each resize).
void on_swap_chain(ID3D12CommandQueue* queue, IDXGISwapChain* chain);
// Each game Present, before the real one (not for DXGI_PRESENT_TEST).
void on_present();
// Each game Present, after the real one returned (not for DXGI_PRESENT_TEST).
void after_present();
// Each ExecuteCommandLists on any queue, before the real one.
void on_execute(ID3D12CommandQueue* queue);
// Called at each Present with the frame time (game state signals, see game_state.h). Null: nobody.
void set_frame_observer(void (*observer)(double ms));

// --- for the controller (controller.h), on the Present thread unless said otherwise -------------------------------

// Run and abort commands go to this handler (abort also stops a manual segment). Without one, run is refused.
void set_run_handler(void (*handler)(const Command& command));
// What a finished segment gives back.
struct SegmentDone {
    SegmentResult result;
    SystemInfo system;
    Settings settings;
    std::string abort_code;
};
using SegmentSink = std::function<void(SegmentDone&&)>;  // called on the writer thread
// Starts recording at the next frame (no wait for a cap); the result goes to `sink` instead of a file.
// False if a segment is already running.
bool start_segment(const Command& command, SegmentSink sink);
bool segment_running();
// The last reading of the sampler thread: sensors and video memory (MB), < 0 before the first one.
void live_sensors(double& gpu_temp_c, double& gpu_mhz, double& video_mb, double& cpu_percent);
void abort_segment(const std::string& code, const std::string& message);
// Writes results/<run_id>.json (suffix _2... if it exists) and one history line per segment. Any thread.
bool write_run(const RunResult& run, std::string& relative_path);
// status.json: state, run_id, result file, stop code, message. Any thread.
void status(const std::string& state, const std::string& run_id, const std::string& result = "",
            const std::string& code = "", const std::string& message = "");
HWND window();
// The benchmark folder, <plugins>\nier_fsr_bench\ (with the final backslash).
std::wstring directory();

}  // namespace bench::metrics
