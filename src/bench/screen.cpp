#include "bench/screen.h"

#include <cmath>

namespace bench {
namespace {

// Camera of the title backdrop, recorded in B2 (identical on every title frame of both sessions).
constexpr float kTitlePosition[3] = {0.77f, 7.48f, 3.26f};
constexpr float kTitleForward[3] = {-0.467f, 0.101f, -0.878f};
constexpr float kTitleTolerance = 0.05f;  // metres, and per forward component

}  // namespace

const char* screen_name(Screen screen) {
    switch (screen) {
        case Screen::Boot: return "boot";
        case Screen::NoScene: return "no_scene";
        case Screen::Title: return "title";
        case Screen::World: return "world";
    }
    return "?";
}

bool ScreenClassifier::is_title_pose(const float position[3], const float forward[3]) {
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(position[i] - kTitlePosition[i]) > kTitleTolerance ||
            std::fabs(forward[i] - kTitleForward[i]) > kTitleTolerance) {
            return false;
        }
    }
    return true;
}

void ScreenClassifier::set(Screen screen) {
    if (screen != screen_) {
        screen_ = screen;
        stable_ms_ = 0;
        stable_frames_ = 0;
        ++changes_;
    }
}

void ScreenClassifier::feed(const FrameSignals& frame) {
    if (!frame.scene) {
        ++empty_run_;
        if (empty_run_ >= kNoSceneFrames || screen_ == Screen::Boot) {
            set(Screen::NoScene);
        }
    } else {
        empty_run_ = 0;
        for (int i = 0; i < 3; ++i) {
            position_[i] = frame.position[i];
            forward_[i] = frame.forward[i];
        }
        if (is_title_pose(frame.position, frame.forward)) {
            set(Screen::Title);
        } else {
            set(Screen::World);
            if (!frame.continuous) {
                stable_ms_ = 0;  // a camera cut: a new shot (or the pause map) starts here
                stable_frames_ = 0;
            }
        }
    }
    stable_ms_ += frame.ms;
    ++stable_frames_;
}

}  // namespace bench
