// Three options about time above 60 FPS, all Off by default (notes/bench/b4.md, "What the engine does with time above 60 FPS").
//
// "60 FPS Jump Control". Every frame, game.bin+0x471960 mixes the player's horizontal speed in the air with the wanted one by
// a fixed share (0.9, 0.93 without input), whatever the length of the frame: at 160 FPS a jump loses its momentum 2.7 times
// too fast. While it is on, the share is raised to the power of the frame's step, which gives the 60 FPS result at any rate.
// The share is measured by running the game's own function on a copy; only the two speeds of the player are written.
// At 60 FPS and below, the game's function runs as it is.
//
// "Even Motion Steps". The game moves by the length of the frame before, 7 to 10 % different from one frame to the next. While
// it is on, the step is the mean of the last frames, and what the mean leaves out is given back little by little, so that
// the clock does not drift. A hitch keeps its true length. Not touched: a step imposed by the game (cutscenes that follow the sound),
// or any step that is not simply the length of the frame.
//
// "60 FPS Button Memory". The game remembers a button press for 20 frames, so that an action asked a little early still comes:
// 333 ms at 60 FPS, 147 ms at 136. game.bin+0x52b220 takes 1 off the eight counters of a player on every call. While it is on,
// that function runs only on the frames where one more 60th of a second has passed. At 60 FPS and below: on every frame, as in the game.
//
// Three jumps of 5 bytes in the code of game.bin, in memory, each written at once, between two frames. The functions concerned
// are first compared, whole, with the known build: one byte of difference and nothing is changed. The jumps stay once put; turned
// off, the game's functions run as they are.
//
// Trials: "air on", "step off", "press on"... in nier_fsr_bench\timestep.txt goes before the menu, "air menu" gives it back.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hooks::time_step {

// Main thread of the game, at Present, once a frame: follows the menu or the command, reports.
void update(bool air_setting, bool step_setting, bool press_setting);

// The mean step. Works on any unit.
class StepMean {
public:
    float next(float step);
    void reset() { *this = {}; }
    double owed() const { return owed_; }  // given by the clock, not yet given to the game

private:
    static constexpr unsigned kFrames = 8;
    float last_[kFrames] = {};
    unsigned count_ = 0, at_ = 0, strange_ = 0;
    double owed_ = 0;
};

// One tick per 60th of a second, at most one per frame. True: this frame has one.
class SixtyClock {
public:
    bool next(float step);

private:
    float waiting_ = 0;
};

using AirControl = void (*)(unsigned char* player, float speed, int along_facing, int fast_blend);
// The game's function `original`, corrected for a step below 1. False when it could not be: `player` is then untouched.
bool steer(AirControl original, unsigned char* player, float speed, int along_facing, int fast_blend, float step);

// A jump (or, with `call`, the target of an existing 5-byte call) at `at`, written in one piece: the 5 bytes must be inside 8
// aligned bytes. `moved` bytes, at least 5, whole instructions without relative address, are copied to run the original;
// for a call, `original` receives the former target.
bool redirect(unsigned char* at, bool call, size_t moved, void* detour, void** original);

// The three jumps, once. False when a byte differs from the known build: nothing is changed.
bool install(unsigned char* game);
void set_on(bool air, bool step, bool press);

}  // namespace hooks::time_step
