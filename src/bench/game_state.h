// Game state signals, one sample per Present (SPEC_BENCH.md § 8.3), and a recorder for test data.
//
// Recorder (B2, development): while <plugins>/nier_fsr_bench/record_states.flag exists, every frame is appended to
// nier_fsr_bench/states/states_<time>.csv. The text of nier_fsr_bench/mark.txt (a label such as "title" or
// "loading", written by the session script) is copied into each line, so recorded frames carry the real screen.
// Only for recording sessions: the file is written from the Present thread.
#pragma once

#include <string>

#include "bench/screen.h"

namespace bench::game_state {

struct Signals {
    double ms = 0;               // time since the previous Present
    unsigned prepasses = 0;      // depth pre-passes in this frame (3D scene)
    unsigned blooms = 0;         // scene ends recognised (bloom)
    unsigned dispatches = 0;     // FSR runs
    bool camera = false;         // scene camera seen in this frame
    bool continuous = false;     // ...and continuous with the previous one
    float position[3] = {};
    float forward[3] = {};
};

// Before the real Present, with the frame time measured by metrics.cpp.
void on_present(double ms);

// Signals of the last frame, and the screen classified from all frames so far (Present thread only).
const Signals& last();
const ScreenClassifier& screen();

std::string csv_header();
std::string csv_line(double t_s, const Signals& s, const std::string& label);

}  // namespace bench::game_state
