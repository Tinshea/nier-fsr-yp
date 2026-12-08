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
    double gpu_mean = -1, fsr_cost = -1, vram_peak = -1, vram_mean = -1, private_peak = -1;  // < 0: not measured
    std::vector<float> frame_ms;                                                              // warm-up removed
    std::vector<std::string> flags;
    std::vector<Thread> threads;
};

struct Run {
    std::string run_id, preset, started;
    std::string gpu, driver, display, os;
    std::string upscaler, mode;
    bool fsr = false, frame_generation = false, reactive_mask = false, object_velocity = false;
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
