// What the results screen shows (SPEC_BENCH.md § 10.2), read back from a results file and history.json. Pure code.
#pragma once

#include <string>
#include <vector>

namespace bench::report {

struct Thread {
    std::string name;
    double cpu_percent = 0;
};

struct Segment {
    std::string scene, name;
    double seconds = 0;
    double fps_mean = 0, fps_p1_low = 0, fps_p01_low = 0, fps_displayed = 0;
    double stutters_per_min = 0;
    int stutters = 0;
    double frame_mean = 0, frame_median = 0, frame_p99 = 0, frame_p999 = 0, frame_max = 0, frame_stddev = 0;
    double load_s = -1, gpu_busy_share = -1;
    double gpu_temp = -1, gpu_mhz = -1, gpu_power = -1, cpu_percent = -1;
    double gpu_mean = -1, fsr_cost = -1, vram_peak = -1, vram_mean = -1, private_peak = -1;  // < 0: not measured
    std::vector<float> frame_ms;                                                              // warm-up removed
    std::vector<float> gpu_ms;                                                                // same frames, or empty
    // One reading a second.
    std::vector<float> temp_s, mhz_s, power_s, cpu_s, vram_s, io_s;
    // Per frame (warm-up removed), or empty in older files.
    std::vector<float> game_ms, present_ms, pipeline_ms;
    // Why the stutters happened (-1: not in this file).
    int stutters_pipeline = -1, stutters_game = -1, stutters_present = -1, stutters_unknown = -1;
    int pipelines_created = -1;
    double pipeline_ms_total = -1, game_ms_mean = -1, present_ms_mean = -1;
    struct Stutter {
        double at_s = 0, ms = 0, game_ms = -1, present_ms = -1, pipeline_ms = 0;
        int pipelines = 0;
        std::string cause;
    };
    std::vector<Stutter> stutter_list;
    int frames = 0, warmup_frames = 0;
    double pacing_diff_ms = -1, share_over_1_5x = -1, gpu_p99 = -1, gpu_max = -1, vram_nonlocal_peak = -1;
    double gpu_memory_mhz = -1, waited_uncap_s = 0;
    std::string uncap;
    std::vector<std::string> flags;
    std::vector<Thread> threads;
};

struct Run {
    std::string run_id, preset, started;
    std::string gpu, driver, display, os;
    std::string cpu, nams_version, plugin_version, game_bin_sha256, nier_fsr_sha256;
    int cpu_threads = 0;
    double ram_gb = -1, vram_total_mb = -1, render_scale = -1;
    std::string upscaler, mode;
    bool fsr = false, frame_generation = false, reactive_mask = false, object_velocity = false;
    bool fast_frame_generation = false, lean_meshes = false, smooth_loading = false, shadow_once = false;
    bool empty_pads = false, jump_control = false, even_steps = false, skip_repeats = false, press_memory = false;
    int sharpness = 0;
    std::vector<Segment> segments;
    std::string aborted_code, aborted_message;
};

// One line of history.json (one segment of one run).
struct History {
    std::string run_id, started, preset, scene, segment, result, upscaler, mode;
    double fps_mean = 0, fps_p1_low = 0;
    bool frame_generation = false;
};

// False: not a results file (`error` says why).
bool parse_run(const std::string& text, Run& out, std::string& error);
// Newest first; lines that cannot be read are skipped.
std::vector<History> parse_history(const std::string& text);

// Differences below this are run-to-run noise and are not coloured (B2: 0.04 to 0.20 %; § 14 allows 2 %).
constexpr double kNoisePercent = 2.0;

}  // namespace bench::report
