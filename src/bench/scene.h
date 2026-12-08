// Scene and preset files (SPEC_BENCH.md § 7.3 and § 12), and driver action lists (same verbs as tools/gamectl.py).
// Pure code, unit tested.
#pragma once

#include <string>
#include <vector>

namespace bench {

// One input action: "tap enter", "hold w", "release w", "mouse 3000 0 12000", "sleep 500".
struct Action {
    enum class Kind { Tap, Hold, Release, Mouse, Sleep } kind = Kind::Sleep;
    std::string key;  // Tap, Hold, Release: a name known to scan_code()
    int dx = 0, dy = 0;
    int ms = 0;       // Mouse: spread over this time; Sleep: wait
};

// "tap enter; sleep 500; mouse 100 0 300". False on an unknown verb or key (`error` says which).
bool parse_actions(const std::string& text, std::vector<Action>& out, std::string& error);
// Keyboard scan code of a key name, 0 if unknown. Extended keys (arrows) have 0x100 added.
unsigned scan_code(const std::string& key);
// Total time an action list takes, in milliseconds (taps count 80 ms).
int duration_ms(const std::vector<Action>& actions);

struct Step {
    enum class Kind { Wait, Segment, Input, WalkTo } kind = Kind::Wait;
    // Wait
    double seconds = 0;
    // Segment
    std::string name;
    double duration_s = 30;
    double warmup_s = 5;
    std::string camera = "hold";           // hold (no input) | input (run `actions` during the segment)
    std::vector<Action> actions;           // Input, and Segment with camera = "input"
    // WalkTo
    float target[3] = {};
    float final_forward[3] = {};
    bool has_final_forward = false;
    double tolerance_m = 1.2;
    double timeout_s = 120;
};

struct Scene {
    std::string id, title;
    std::string save;            // file name in nier_fsr_bench/saves/
    float spawn[3] = {};
    double spawn_tolerance_m = 8;
    bool has_spawn = false;
    double settle_s = 3;         // after the world appears, before the first step
    std::vector<Step> steps;
};

// `id_from_file` must match the file's `id`. False: `error` names the line or key.
bool parse_scene(const std::string& text, const std::string& id_from_file, Scene& out, std::string& error);

struct Preset {
    std::string id, title;
    std::vector<std::string> scenes;
};

bool parse_preset(const std::string& text, const std::string& id_from_file, Preset& out, std::string& error);

// Scene, preset and run identifiers: [A-Za-z0-9_.-], 1 to 64 characters (also file names).
bool valid_id(const std::string& id);

}  // namespace bench
