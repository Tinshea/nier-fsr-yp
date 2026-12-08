// Benchmark results file (SPEC_BENCH.md § 9.4, schema version 1) and command file (§ 11.1). Pure code, unit
// tested; tools/bench/schema.py checks the same schema on the Python side.
#pragma once

#include <string>
#include <vector>

#include "bench/json.h"
#include "bench/stats.h"

namespace bench {

constexpr int kSchemaVersion = 1;

// --- command file: <plugins>/nier_fsr_bench/command.json --------------------------------------------------------

// {"command": "run", "run_id": "quick_1", "preset": "quick"}: a whole preset (phase B2, controller.h).
struct Command {
    enum class Kind { Segment, Abort, Run } kind = Kind::Segment;
    std::string preset;         // Run: a file name in nier_fsr_bench/presets/ (without .toml)
    std::string run_id;         // [A-Za-z0-9_.-], 1 to 64 characters; also the result file name
    std::string scene = "manual";
    std::string name = "segment";
    std::string variant;
    double duration_s = 30;     // measured part, after the warm-up
    double warmup_s = 10;
    bool wait_uncapped = true;  // wait for the end of the post-load 60 FPS cap first (§ 8.3)
    double uncap_timeout_s = 240;
};

// False: `code` is a stop code (E_CONFIG_KEY for an unknown key or a bad value) and `message` explains.
bool parse_command(const std::string& text, Command& out, std::string& code, std::string& message);

// --- results -------------------------------------------------------------------------------------------------------

struct SystemInfo {
    std::string gpu, driver, display, game_bin_sha256, nier_fsr_sha256, nams_version, plugin_version, os;
};

struct Settings {
    json::Value nier_fsr_file;  // nier_fsr.json as read (null if absent or invalid)
    bool fsr = false;
    std::string upscaler;       // "4" or "3.1"
    std::string mode;           // off, native, quality, balanced, performance, ultra
    int sharpness_percent = 0;
    bool frame_generation = false;
    bool reactive_mask = false;
    bool object_velocity = false;
    double render_scale = -1;   // lodmod.toml; < 0: unknown
};

struct ThreadCpu {
    unsigned long id = 0;
    std::string name;
    double cpu_percent = 0;  // of one core, over the measured part
};

struct SegmentResult {
    std::string name, variant;
    SegmentStats stats;
    std::vector<double> frame_ms;  // series for graphs, warm-up included
    std::vector<double> gpu_ms;
    unsigned warmup_frames = 0;
    std::string uncap;              // "detected", "timeout", "not_waited"
    double waited_uncap_s = 0;
    std::vector<ThreadCpu> threads;  // busiest first
    std::string fps_displayed_source = "generation_requests";
};

struct SceneResult {
    std::string id;
    double spawn_error_m = -1;  // < 0: not checked
    std::vector<SegmentResult> segments;
};

struct RunResult {
    std::string run_id;
    std::string mode = "in_game";  // in_game | lab
    std::string preset = "dev_segment";
    std::string started;           // local time, ISO 8601
    SystemInfo system;
    Settings settings;
    std::vector<SceneResult> scenes;
    std::string aborted_code;      // empty: not aborted
    std::string aborted_message;
};

std::string to_json(const RunResult& run);

// Writes a parsed value (used to copy nier_fsr.json into the results).
void write_value(json::Writer& w, const char* key, const json::Value& value);

}  // namespace bench
