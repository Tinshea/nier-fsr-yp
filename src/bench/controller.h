// Benchmark controller (SPEC_BENCH.md § 8, phase B2): runs a preset from the title screen, scene after scene.
//
// For each scene: copy its save into the dedicated slot, navigate title -> Continue -> slot 3 -> Yes -> Start Game,
// wait for the world, check the spawn, play the steps (wait, input, walk_to, segment), then pause -> SYSTEM ->
// Return to Title Screen -> Yes. Every key is followed by a check of the screen (screen.h); a screen that does not
// match stops the run without sending anything else. Menu paths are the ones observed in B2 (notes/bench/b2.md).
//
// Files in <plugins>\nier_fsr_bench\: presets\<id>.toml, scenes\<id>.toml, saves\<file> with saves\saves.lock
// (JSON: {"<file>": "<sha256>"}), and during a run PENDING_RESTORE.json and run_backup\ (run_safety.h).
// The saves folder is Documents\My Games\NieR_Automata; the dedicated slot is SlotData_2.dat (third slot, the
// user's decision in B0).
#pragma once

#include <string>

#include "bench/results.h"

namespace bench::controller {

// Run and abort commands (from metrics.cpp, Present thread).
void on_command(const Command& command);
// Each Present, after the game state was updated.
void on_frame(double ms);
bool running();

// --- for the overlay, on the Present thread -----------------------------------------------------------------------

// Why a run cannot start now (empty: it can).
std::string start_blocker();
struct Progress {
    bool active = false;
    std::string title;    // the scene
    std::string segment;  // segment name, or what is happening
    float fraction = -1;  // of the current segment, < 0 outside segments
    std::string card;     // the act's one line
    int act = 0, acts = 0;
    bool opening = false;  // show the act's title card
    bool loading = false;  // the act is loading: cover the picture
};
Progress progress();
// How the last run ended. True once per run.
struct Outcome {
    std::string run_id;
    std::string result;  // results file relative to the benchmark folder (empty: none)
    std::string code;    // stop code (empty: done)
    std::string message;
};
bool take_outcome(Outcome& out);

}  // namespace bench::controller
