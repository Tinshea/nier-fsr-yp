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
    bool record = false;        // Run: the player plays each act and is recorded (tape.h); no results are written
};

// False: `code` is a stop code (E_CONFIG_KEY for an unknown key or a bad value) and `message` explains.
bool parse_command(const std::string& text, Command& out, std::string& code, std::string& message);

// --- results -------------------------------------------------------------------------------------------------------

struct SystemInfo {
    std::string gpu, driver, display, game_bin_sha256, nier_fsr_sha256, nams_version, plugin_version, os;
    std::string cpu;
    unsigned cpu_threads = 0;
    double ram_gb = -1, vram_total_mb = -1;
};

// One reading a second during a segment. < 0: not reported.
struct SensorSeries {
    std::vector<double> gpu_temp_c, gpu_core_mhz, gpu_memory_mhz, gpu_power_percent, cpu_percent, vram_mb;
    std::vector<double> io_read_mb;  // read from files by the game during each second
};

struct Settings {
    json::Value nier_fsr_file;  // nier_fsr.json as read (null if absent or invalid)
    bool fsr = false;
    std::string upscaler;       // "4" or "3.1"
    std::string mode;           // off, native, quality, balanced, performance, ultra
    int sharpness_percent = 0;
    bool frame_generation = false;
    bool fast_frame_generation = false;  // only acts with FSR off
    bool lean_meshes = false;
    bool smooth_loading = false;
    bool shadow_once = false;
    bool empty_pads = false;
    bool jump_control = false;
    bool even_steps = false;
    bool skip_repeats = false;
    bool press_memory = false;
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
    std::vector<double> game_ms, present_ms, pipeline_ms;  // per frame, see stats.h
    std::vector<unsigned> pipelines;
    unsigned warmup_frames = 0;
    std::string uncap;              // "detected", "timeout", "not_waited"
    double waited_uncap_s = 0;
    std::vector<ThreadCpu> threads;  // busiest first
    // Sensors over the segment (mean; temperature: highest). < 0: not reported.
    double gpu_temp_c = -1, gpu_core_mhz = -1, gpu_memory_mhz = -1, gpu_power_percent = -1, cpu_percent = -1;
    std::string fps_displayed_source = "generation_requests";
    SensorSeries sensor_series;
};

struct SceneResult {
    std::string id;
    double spawn_error_m = -1;  // < 0: not checked
    std::vector<SegmentResult> segments;
    double load_s = -1;         // time to load the place; < 0: not loaded by a jump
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
