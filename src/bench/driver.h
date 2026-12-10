// Input for the benchmark controller (SPEC_BENCH.md § 6.4 and § 8.2).
//
// - Injection: keys (scan codes) and relative mouse moves with SendInput, marked with kMarker in dwExtraInfo, played
//   by an action thread. Nothing is sent unless the game window is in the foreground (focus_lost() turns true).
// - Watch: low-level keyboard and mouse hooks on their own thread (a message loop, so the system never waits on the
//   action thread), plus XInput packet numbers. Any input without the marker is the player's: user_input() turns
//   true and the controller stops.
// Hooks exist only between start() and stop(), that is during a run.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "bench/scene.h"

namespace bench::driver {

constexpr ULONG_PTR kMarker = 0x4E465342;  // "NFSB"

// The game window (from the swap chain).
void set_window(HWND window);
bool start();
// Releases held keys, removes the hooks, joins the threads.
void stop();
bool running();

// Appends actions to the queue (played in order, never two at once).
void queue(const std::vector<Action>& actions);
// Actions queued or playing.
bool busy();
// Drops queued actions and releases held keys.
void cancel();

// One input now, from the caller's thread (the fight pilot, which times its own inputs): nothing is sent unless the
// game is in front. The caller releases what it holds.
void send(const Action& action);
void turn(int dx);

bool foreground();
// Recording: the player plays, only Esc (or Start held) stops. Reset by start().
void let_the_player_play();
// Set once and kept until start(): which real input was seen, or "" if none.
bool user_input(std::string* what = nullptr);
bool focus_lost();

}  // namespace bench::driver
