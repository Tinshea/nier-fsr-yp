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

#include "bench/results.h"

namespace bench::controller {

// Run and abort commands (from metrics.cpp, Present thread).
void on_command(const Command& command);
// Each Present, after the game state was updated.
void on_frame(double ms);
bool running();

}  // namespace bench::controller
