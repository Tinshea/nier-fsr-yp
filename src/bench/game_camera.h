// Imposed camera (SPEC_BENCH.md § 9.5): the game's own camera is driven along a path, so the game itself computes
// visibility, level of detail and shadows for that viewpoint.
//
// Found in game.bin (research B4): the camera object cCameraGame is static (+0x1020bb0) and every camera mode sets
// its view through one small setter, +0x1842a0(camera, position, target, up), seen writing it each frame with a
// hardware breakpoint. That setter is replaced (one 16-byte write in the game's code, on first use) by a function
// that does the same and, while a path plays, with our values. Stopping gives the camera back at once. In follow
// mode the anchor is the game camera's own target (+0x100), which we never write.
#pragma once

#include <string>

#include "bench/camera_path.h"

namespace bench::game_camera {

// Starts `path` at the game's next camera update; the camera is given back after the last key. False (and a log line)
// if the game's code is not the expected one.
bool play(const CameraPath& path);

void stop();

// The game's camera object after checking the code, or null. For the research tools.
const unsigned char* object();

// Logs the position, target and up vector the game's camera holds now (read only).
void probe();

}  // namespace bench::game_camera
