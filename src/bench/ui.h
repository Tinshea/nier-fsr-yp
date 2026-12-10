// The overlay screens (SPEC_BENCH.md § 10.2), drawn with Dear ImGui into the current frame. No D3D and no game
// access, so that tests can render every screen offline. Keyboard, mouse and gamepad come from the ImGui IO.
#pragma once

#include <string>
#include <vector>

#include "bench/report.h"

namespace bench::ui {

enum class Page { Hidden, Home, ConfirmStart, Results, Message };

// What the player asked for in this frame.
enum class Action { None, AskStart, Start, ShowResults, Close };

struct Model {
    Page page = Page::Hidden;
    // Why Start is not possible right now (empty: possible).
    std::string start_blocked;
    // Results page.
    bool has_run = false;
    report::Run run;
    std::vector<report::History> history;
    int tab = 0;       // 0 Summary, 1 Frame times, 2 Sensors, 3 Diagnosis, 4 System, 5 History
    int segment = 0;   // Frame times and Details
    int compare = -1;  // History line compared with the current run
    // Message page (a run that stopped without results).
    std::string message_title, message;
    // Set when the page changes, so that the first button gets the keyboard focus.
    bool focus = true;
};

struct Hud {
    std::string title;    // scene, or what is happening
    std::string segment;  // may be empty
    float fraction = -1;  // < 0: no progress bar
    float fps = 0;        // 0: not shown
    std::string sensors;  // may be empty
    // Live statistics of the act being measured (0 or empty: not shown).
    const float* curve = nullptr;  // frame times in ms, oldest first
    int curve_count = 0;
    float frame_ms = 0, average_fps = 0, low_fps = 0, displayed_fps = 0;
    float fsr_ms = -1;
    std::string pool;
    float cover_alpha = 1;  // below 1: the cover is fading out
    std::string hint;     // "Esc: abort"
    // The title card of an act, in the middle of the screen (title and one line).
    bool card = false;
    bool cover = false;  // the act is loading: hide the picture entirely
    std::string card_line;
    int act = 0, acts = 0;
};

constexpr int kTabs = 6;

// Colours, spacing and font size for a display of this height. Call once per context and after a resize.
void apply_style(float display_height);
Action draw(Model& model);
void draw_hud(const Hud& hud);

}  // namespace bench::ui
