// Research tool: who writes the game's camera? Hardware data breakpoints on the view position (+0x10) and on the
// game camera's own eye (+0xf0), on every thread, for a few frames; the distinct call stacks are then logged.
// Nothing is written into the game. Command "camera trace" (game_jump.h).
#pragma once

#include <cstdint>

namespace bench::camera_trace {

// Starts tracing the camera object at `camera`.
void start(const uint8_t* camera);

// At each Present: after a few frames, removes the breakpoints and logs what was seen.
void on_present();

}  // namespace bench::camera_trace
