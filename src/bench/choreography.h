// Fight choreography (SPEC_BENCH.md § 7.4): 2B's moves, each at a fixed time from the start, and the camera path that
// goes with them. Pure code, unit tested: a file becomes the action list the driver plays.
//
//   camera = "ruins_fight"          # optional: bench/paths/<name>.toml, started with the first move
//   [[move]]
//   t = 5.0                         # seconds from the start
//   do = "run"                      # see below
//
//   do = "run"          dir, s      hold a direction (forward, back, left, right)
//   do = "jump"
//   do = "double_jump"
//   do = "glide"        s           double jump, jump held for s seconds
//   do = "dodge"        dir         the direction twice
//   do = "dash"         dir, s      the direction twice, held the second time
//   do = "switch_weapon"            the other weapon set
//   do = "light_attack"
//   do = "heavy_attack"
//   do = "combo"        hits        "LLLH": light (L) and heavy (H) attacks, 0.3 s apart
//   do = "pod_fire"     s
//   do = "lock_on"
//
// Moves may overlap (attacking while running), but a key cannot be pressed while it is already down.
#pragma once

#include <string>
#include <vector>

#include "bench/scene.h"

namespace bench {

struct Choreography {
    std::string camera;           // "" : the game's camera
    std::vector<Action> actions;  // At, Hold, Release
    double duration_s = 0;        // until the last key is released
};

bool parse_choreography(const std::string& text, Choreography& out, std::string& error);

}  // namespace bench
