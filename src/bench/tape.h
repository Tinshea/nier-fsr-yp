// A tape: what a player did in one act, so the benchmark can do it again (SPEC_BENCH.md § 7.4). Pure code, unit
// tested: no game access here.
//
// Recorded: 2B's position, the camera, and the controls as the player used them (gamepad and keyboard). Played back:
// the camera exactly (imposed, game_camera.h; a turning one in fights), and the gamepad itself given to the game
// (input_block::feed), its stick aimed again for the camera in use and bent back towards the recorded positions.
// Enemies are the game's own: what they do can differ.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "bench/camera_path.h"
#include "bench/scene.h"

namespace bench {

// Gamepad buttons, as XInput numbers them.
constexpr uint16_t kPadUp = 0x0001, kPadDown = 0x0002, kPadStart = 0x0010, kPadBack = 0x0020, kPadLB = 0x0100,
                   kPadRB = 0x0200, kPadA = 0x1000, kPadX = 0x4000, kPadY = 0x8000;
// Keyboard and mouse, one bit each.
constexpr uint16_t kKeyLight = 1, kKeyHeavy = 2, kKeyJump = 4, kKeyFire = 8, kKeyLock = 16, kKeySwitch = 32;

struct Sample {
    double t = 0;  // seconds from the start of the recording
    float player[3] = {};
    float eye[3] = {};
    float look[3] = {};
    uint16_t pad = 0;
    int rt = 0;              // right trigger, 0 to 255 (dodge)
    int stick_x = 0, stick_y = 0;  // left stick, -32768 to 32767
    uint16_t keys = 0;
};

struct Tape {
    std::vector<Sample> samples;  // times increasing
    double duration() const { return samples.empty() ? 0 : samples.back().t; }
};

std::string write_tape(const Tape& tape);
// False if there are fewer than two good samples.
bool parse_tape(const std::string& text, Tape& out);
// The recorded camera, for game_camera::play.
CameraPath camera_of(const Tape& tape);

struct TapeOrder {
    // The gamepad to give to the game.
    uint16_t buttons = 0;
    int rt = 0;
    int stick_x = 0, stick_y = 0;
    std::vector<Action> keys;  // what was played on the keyboard and mouse: Hold and Release, in order
    bool over = false;         // the tape has ended; every key has been released
    float off = 0;             // metres between 2B and where the player was at this time
};

// The flight unit act has no recording: weave, fire all along, slash and dodge now and then. `t`: seconds.
TapeOrder flight_order(double t);

class TapePilot {
public:
    explicit TapePilot(Tape tape) : tape_(std::move(tape)) {}
    // `now_s`: seconds since the start, never decreasing. `self`: where 2B is. `forward`: where the camera in use
    // looks (from the camera to its target).
    TapeOrder tick(double now_s, const float self[3], const float forward[3]);
    std::vector<Action> release_all();

private:
    struct Later {
        double at;
        bool down;
        std::string key;
    };
    void controls(const Sample& s, TapeOrder& out);
    void set(TapeOrder& out, const std::string& key, bool down);

    Tape tape_;
    size_t next_ = 0;  // first sample not yet played
    uint16_t buttons_ = 0;  // the fight buttons held by the last played sample
    std::vector<Later> later_;
    std::vector<std::string> down_;
};

}  // namespace bench
