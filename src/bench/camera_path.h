// Camera paths of the show (SPEC_BENCH.md § 9.5): timed keys, smooth interpolation. No game access here.
//
//   anchor = "world"          # or "follow": positions are offsets from the point the game camera looks at (2B)
//   [[key]]
//   t = 0.0                   # seconds, increasing
//   pos = [0.0, 2.0, 5.0]     # camera position
//   look = [0.0, 0.0, 0.0]    # point looked at
#pragma once

#include <string>
#include <vector>

namespace bench {

struct CameraKey {
    double t = 0;
    float pos[3] = {};
    float look[3] = {};
};

struct CameraPath {
    bool follow = false;
    std::vector<CameraKey> keys;  // at least two, times strictly increasing, the first at 0

    double duration() const { return keys.empty() ? 0 : keys.back().t; }
    // Position and look-at point at time `t`, clamped to the path. Passes through every key.
    void at(double t, float pos[3], float look[3]) const;
};

// A camera turning around the followed point for `duration_s`, one turn every `turn_s` (fights).
CameraPath orbit_path(double duration_s, double turn_s, float radius, float height);

// False on any error; `error` then says which one.
bool parse_camera_path(const std::string& text, CameraPath& out, std::string& error);

}  // namespace bench
