// What the game shows, from per-frame signals (SPEC_BENCH.md § 8.3). Pure code, replayed in tests on frames recorded in
// game (tests/data/bench_states/).
//
// Established in B2 (notes/bench/b2.md), NieR:Automata 1.0.x with NAMS:
// - the title screen and every menu over it (main menu, Load Game, the "Start Menu" after picking a slot) render a 3D
//   backdrop: depth pre-pass and scene camera, at a fixed camera pose. That pose is the title fingerprint;
// - loading screens, the SYSTEM page of the pause menu and the cuts between them render no scene at all;
// - in the world, the camera is continuous; the MAP page of the pause menu renders the map with a cut to a camera far
//   above the world.
#pragma once

namespace bench {

struct FrameSignals {
    double ms = 0;            // time since the previous Present
    bool scene = false;       // depth pre-pass and scene camera in this frame
    bool continuous = false;  // camera continuous with the previous frame's
    float position[3] = {};
    float forward[3] = {};
};

enum class Screen {
    Boot,     // no frame classified yet
    NoScene,  // loading, pause SYSTEM page, transitions
    Title,    // title backdrop (title screen and its menus)
    World,    // a camera in the world (gameplay, or the pause map)
};

const char* screen_name(Screen screen);

class ScreenClassifier {
public:
    void feed(const FrameSignals& frame);

    Screen screen() const { return screen_; }
    // Seconds spent in the current screen; for World, since the last camera cut (a cut restarts it).
    double stable_s() const { return stable_ms_ / 1000.0; }
    // Frames seen in the current screen (same reset rules as stable_s).
    unsigned long long stable_frames() const { return stable_frames_; }
    const float* position() const { return position_; }
    const float* forward() const { return forward_; }
    // Number of screen changes so far (lets a waiting caller notice "it changed, then came back").
    unsigned long long changes() const { return changes_; }

    // Frames without a scene before NoScene is declared (single empty frames happen between screens).
    static constexpr unsigned kNoSceneFrames = 3;
    static bool is_title_pose(const float position[3], const float forward[3]);

private:
    void set(Screen screen);

    Screen screen_ = Screen::Boot;
    double stable_ms_ = 0;
    unsigned long long stable_frames_ = 0;
    unsigned empty_run_ = 0;
    unsigned long long changes_ = 0;
    float position_[3] = {};
    float forward_[3] = {};
};

}  // namespace bench
