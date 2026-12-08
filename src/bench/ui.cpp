#include "bench/ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui.h"

namespace bench::ui {
namespace {

// Warm off-white on dark translucent panels, thin lines. No game asset (§ 0.7).
const ImVec4 kText(0.92f, 0.89f, 0.82f, 1.0f);
const ImVec4 kDim(0.64f, 0.61f, 0.55f, 1.0f);
const ImVec4 kPanel(0.09f, 0.085f, 0.075f, 0.97f);
const ImVec4 kLine(0.55f, 0.52f, 0.45f, 0.55f);
const ImVec4 kRaised(0.22f, 0.21f, 0.18f, 0.85f);
const ImVec4 kAccent(0.72f, 0.67f, 0.54f, 1.0f);
const ImVec4 kBetter(0.55f, 0.80f, 0.50f, 1.0f);
const ImVec4 kWorse(0.92f, 0.52f, 0.42f, 1.0f);
const ImVec4 kWarning(0.93f, 0.76f, 0.42f, 1.0f);

float g_unit = 20.0f;  // font size in pixels: every size is a multiple of it

bool button(const char* label, bool enabled = true, float width = 14.0f) {
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(label, ImVec2(g_unit * width, g_unit * 1.8f));
    ImGui::EndDisabled();
    return pressed;
}

void focus_first(Model& m) {
    if (m.focus) {
        ImGui::SetKeyboardFocusHere();
        m.focus = false;
    }
}

bool begin_panel(const char* name, float width_units, float height_units) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 size(std::min(display.x * 0.94f, g_unit * width_units),
                      height_units > 0 ? std::min(display.y * 0.9f, g_unit * height_units) : 0.0f);
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   (height_units > 0 ? 0 : ImGuiWindowFlags_AlwaysAutoResize);
    return ImGui::Begin(name, nullptr, flags);
}

void title(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::Separator();
    ImGui::Spacing();
}

std::string describe_settings(const report::Run& run) {
    if (!run.fsr) return "FSR off";
    std::string out = "FSR " + run.upscaler + ", mode " + run.mode + ", sharpness " + std::to_string(run.sharpness) +
                      " %, frame generation " + (run.frame_generation ? "on" : "off");
    out += std::string(", reactive mask ") + (run.reactive_mask ? "on" : "off");
    out += std::string(", object velocity ") + (run.object_velocity ? "on" : "off");
    return out;
}

bool table(const char* id, std::initializer_list<const char*> headers, float height = 0) {
    ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (height > 0) flags |= ImGuiTableFlags_ScrollY;
    if (!ImGui::BeginTable(id, static_cast<int>(headers.size()), flags, ImVec2(0, height))) return false;
    bool first = true;
    for (const char* h : headers) {
        ImGui::TableSetupColumn(h, 0, first ? 2.2f : 1.0f);
        first = false;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    return true;
}

void cell(const char* format, ...) IM_FMTARGS(1);
void cell(const char* format, ...) {
    ImGui::TableNextColumn();
    va_list args;
    va_start(args, format);
    ImGui::TextV(format, args);
    va_end(args);
}

void measured(double value, const char* format) {
    ImGui::TableNextColumn();
    if (value < 0) {
        ImGui::TextColored(kDim, "-");
    } else {
        ImGui::Text(format, value);
    }
}

void summary(const report::Run& run) {
    if (!run.aborted_code.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
        ImGui::TextWrapped("The run stopped early: %s (%s). Saves and settings were restored.",
                           run.aborted_message.c_str(), run.aborted_code.c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }
    if (table("summary", {"Segment", "Average FPS", "1 % low", "Stutters/min", "Displayed FPS"})) {
        for (const report::Segment& s : run.segments) {
            ImGui::TableNextRow();
            cell("%s: %s", s.scene.c_str(), s.name.c_str());
            cell("%.1f", s.fps_mean);
            cell("%.1f", s.fps_p1_low);
            cell("%.1f", s.stutters_per_min);
            if (run.frame_generation) {
                cell("%.1f", s.fps_displayed);
            } else {
                ImGui::TableNextColumn();
                ImGui::TextColored(kDim, "-");
            }
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    for (const report::Segment& s : run.segments) {
        for (const std::string& flag : s.flags) {
            ImGui::TextColored(kWarning, "%s: %s", s.name.c_str(),
                               flag == "shader_compilation_suspected" ? "a very long frame, shader compilation suspected"
                               : flag == "too_short"                  ? "too short for reliable percentiles"
                               : flag == "no_gpu_time"                ? "no GPU time"
                                                                      : flag.c_str());
        }
    }
    if (run.frame_generation) {
        ImGui::TextColored(kDim, "Displayed FPS is computed from the frames FSR was asked to generate.");
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", describe_settings(run).c_str());
    ImGui::TextColored(kDim, "%s, driver %s, %s", run.gpu.c_str(), run.driver.c_str(), run.display.c_str());
    ImGui::TextColored(kDim, "%s, preset %s, %s", run.os.c_str(), run.preset.c_str(), run.started.c_str());
}

void segment_picker(Model& m) {
    for (int i = 0; i < static_cast<int>(m.run.segments.size()); ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::RadioButton(m.run.segments[static_cast<size_t>(i)].name.c_str(), m.segment == i)) m.segment = i;
    }
    m.segment = std::clamp(m.segment, 0, std::max(0, static_cast<int>(m.run.segments.size()) - 1));
}

void frame_times(Model& m) {
    if (m.run.segments.empty()) return;
    segment_picker(m);
    const report::Segment& s = m.run.segments[static_cast<size_t>(m.segment)];
    if (s.frame_ms.empty()) {
        ImGui::TextColored(kDim, "No frame times in this file.");
        return;
    }
    // The graph shows the worst frame of each bucket, so that no stutter disappears.
    constexpr int kPoints = 600;
    const int count = static_cast<int>(s.frame_ms.size());
    const int points = std::min(count, kPoints);
    std::vector<float> worst(static_cast<size_t>(points), 0.0f);
    for (int i = 0; i < count; ++i) {
        float& bucket = worst[static_cast<size_t>(static_cast<long long>(i) * points / count)];
        bucket = std::max(bucket, s.frame_ms[static_cast<size_t>(i)]);
    }
    const float top = static_cast<float>(std::max(s.frame_p999 * 1.2, s.frame_median * 2.0));
    char overlay[64];
    std::snprintf(overlay, sizeof(overlay), "frame time, ms (scale 0 to %.0f)", top);
    ImGui::PlotLines("##times", worst.data(), points, 0, overlay, 0.0f, top,
                     ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 8));
    constexpr int kBins = 50;
    float bins[kBins] = {};
    const float low = *std::min_element(s.frame_ms.begin(), s.frame_ms.end());
    const float range = std::max(0.001f, top - low);
    for (float ms : s.frame_ms) {
        ++bins[std::clamp(static_cast<int>((ms - low) / range * kBins), 0, kBins - 1)];
    }
    std::snprintf(overlay, sizeof(overlay), "frames per frame time, %.1f to %.1f ms", low, top);
    ImGui::PlotHistogram("##histogram", bins, kBins, 0, overlay, 0.0f, FLT_MAX,
                         ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 5));
    if (table("percentiles", {"Frame time (ms)", "Mean", "Median", "99th", "99.9th", "Max", "Std dev"})) {
        ImGui::TableNextRow();
        cell("%d frames", count);
        cell("%.2f", s.frame_mean);
        cell("%.2f", s.frame_median);
        cell("%.2f", s.frame_p99);
        cell("%.2f", s.frame_p999);
        cell("%.2f", s.frame_max);
        cell("%.2f", s.frame_stddev);
        ImGui::EndTable();
    }
}

void difference(double now, double before) {
    ImGui::TableNextColumn();
    if (before <= 0) {
        ImGui::TextColored(kDim, "-");
        return;
    }
    const double percent = 100.0 * (now - before) / before;
    const ImVec4 colour = std::fabs(percent) < report::kNoisePercent ? kDim : percent > 0 ? kBetter : kWorse;
    ImGui::TextColored(colour, "%+.1f %%", percent);
}

void history(Model& m) {
    if (m.compare >= 0 && m.compare < static_cast<int>(m.history.size())) {
        const std::string chosen = m.history[static_cast<size_t>(m.compare)].run_id;
        const std::string started = m.history[static_cast<size_t>(m.compare)].started;
        ImGui::Text("This run compared with %s (%s)", chosen.c_str(), started.c_str());
        if (table("compare", {"Segment", "FPS now", "FPS then", "Change", "1 % low change"})) {
            for (const report::Segment& s : m.run.segments) {
                const report::History* other = nullptr;
                for (const report::History& h : m.history) {
                    if (h.run_id == chosen && h.started == started && h.scene == s.scene && h.segment == s.name) {
                        other = &h;
                    }
                }
                ImGui::TableNextRow();
                cell("%s: %s", s.scene.c_str(), s.name.c_str());
                cell("%.1f", s.fps_mean);
                measured(other ? other->fps_mean : -1, "%.1f");
                difference(s.fps_mean, other ? other->fps_mean : 0);
                difference(s.fps_p1_low, other ? other->fps_p1_low : 0);
            }
            ImGui::EndTable();
        }
        ImGui::TextColored(kDim, "Differences under %.0f %% are run-to-run noise.", report::kNoisePercent);
        ImGui::Spacing();
    } else {
        ImGui::TextColored(kDim, "Choose a line to compare it with this run.");
    }
    if (table("history", {"Run", "Segment", "FPS", "1 % low", "Upscaler", "Mode", "Frame gen."},
              ImGui::GetContentRegionAvail().y)) {
        for (int i = 0; i < static_cast<int>(m.history.size()); ++i) {
            const report::History& h = m.history[static_cast<size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            if (ImGui::Selectable((h.started + "  " + h.preset).c_str(), m.compare == i,
                                  ImGuiSelectableFlags_SpanAllColumns)) {
                m.compare = i;
            }
            ImGui::PopID();
            cell("%s", h.segment.c_str());
            cell("%.1f", h.fps_mean);
            cell("%.1f", h.fps_p1_low);
            cell("%s", h.upscaler.c_str());
            cell("%s", h.mode.c_str());
            cell("%s", h.frame_generation ? "on" : "off");
        }
        ImGui::EndTable();
    }
}

void details(Model& m) {
    if (m.run.segments.empty()) return;
    if (table("details", {"Segment", "Seconds", "GPU ms", "FSR ms", "VRAM peak MB", "VRAM mean MB", "Process MB"})) {
        for (const report::Segment& s : m.run.segments) {
            ImGui::TableNextRow();
            cell("%s", s.name.c_str());
            cell("%.1f", s.seconds);
            measured(s.gpu_mean, "%.2f");
            measured(s.fsr_cost, "%.2f");
            measured(s.vram_peak, "%.0f");
            measured(s.vram_mean, "%.0f");
            measured(s.private_peak, "%.0f");
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    segment_picker(m);
    const report::Segment& s = m.run.segments[static_cast<size_t>(m.segment)];
    if (table("threads", {"Busiest threads", "% of one core"})) {
        for (size_t i = 0; i < std::min<size_t>(s.threads.size(), 8); ++i) {
            ImGui::TableNextRow();
            cell("%s", s.threads[i].name.empty() ? "(unnamed)" : s.threads[i].name.c_str());
            cell("%.1f", s.threads[i].cpu_percent);
        }
        ImGui::EndTable();
    }
}

Action results(Model& m) {
    Action action = Action::None;
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) {
        m.tab = (m.tab + 1) % kTabs;
        m.focus = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) {
        m.tab = (m.tab + kTabs - 1) % kTabs;
        m.focus = true;
    }
    if (begin_panel("##results", 54, 36)) {
        title("Benchmark results");
        if (!m.has_run) {
            ImGui::TextUnformatted("No results yet.");
            ImGui::Spacing();
            focus_first(m);
            if (button("Close")) action = Action::Close;
        } else {
            const char* names[kTabs] = {"Summary", "Frame times", "History", "Details"};
            for (int i = 0; i < kTabs; ++i) {
                if (i) ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button, m.tab == i ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered)
                                                                  : ImVec4(0, 0, 0, 0));
                if (m.tab == i) focus_first(m);
                if (button(names[i], true, 8.5f)) m.tab = i;
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
            if (button("Close", true, 6)) action = Action::Close;
            ImGui::Separator();
            ImGui::BeginChild("##page", ImVec2(0, -g_unit * 1.6f), ImGuiChildFlags_NavFlattened);
            if (m.tab == 0) summary(m.run);
            if (m.tab == 1) frame_times(m);
            if (m.tab == 2) history(m);
            if (m.tab == 3) details(m);
            ImGui::EndChild();
            ImGui::TextColored(kDim, "Arrows: move   Enter / A: choose   Tab / LB RB: tabs   Esc / B: close");
        }
    }
    ImGui::End();
    return action;
}

}  // namespace

void apply_style(float display_height) {
    g_unit = std::round(std::clamp(display_height / 1080.0f, 0.75f, 2.5f) * 18.0f);
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = style.FrameRounding = style.TabRounding = style.PopupRounding = 0.0f;
    style.WindowBorderSize = style.FrameBorderSize = 1.0f;
    style.WindowPadding = ImVec2(g_unit * 0.9f, g_unit * 0.8f);
    style.FramePadding = ImVec2(g_unit * 0.4f, g_unit * 0.2f);
    style.ItemSpacing = ImVec2(g_unit * 0.4f, g_unit * 0.35f);
    style.CellPadding = ImVec2(g_unit * 0.35f, g_unit * 0.2f);
    style.FontSizeBase = g_unit;
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kDim;
    c[ImGuiCol_WindowBg] = kPanel;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Border] = kLine;
    c[ImGuiCol_Separator] = kLine;
    c[ImGuiCol_Button] = kRaised;
    c[ImGuiCol_ButtonHovered] = ImVec4(0.42f, 0.39f, 0.31f, 0.95f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.52f, 0.48f, 0.38f, 1.0f);
    c[ImGuiCol_FrameBg] = kRaised;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_Header] = ImVec4(0.38f, 0.35f, 0.28f, 0.85f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_CheckMark] = kAccent;
    c[ImGuiCol_PlotLines] = kAccent;
    c[ImGuiCol_PlotHistogram] = kAccent;
    c[ImGuiCol_NavCursor] = kText;
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.17f, 0.16f, 0.14f, 1.0f);
    c[ImGuiCol_TableBorderLight] = ImVec4(kLine.x, kLine.y, kLine.z, 0.25f);
    ImGui::GetStyle() = style;
}

Action draw(Model& m) {
    Action action = Action::None;
    if (m.page == Page::Hidden) return action;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize, IM_COL32(0, 0, 0, 110));
    switch (m.page) {
        case Page::Hidden:
            break;
        case Page::Home:
            if (begin_panel("##home", 30, 0)) {
                title("Benchmark");
                focus_first(m);
                if (button("Run the Quick benchmark", m.start_blocked.empty(), 28)) action = Action::AskStart;
                if (button("Results", true, 28)) action = Action::ShowResults;
                if (button("Close", true, 28)) action = Action::Close;
                if (!m.start_blocked.empty()) {
                    ImGui::PushTextWrapPos(g_unit * 28);
                    ImGui::TextColored(kWarning, "%s", m.start_blocked.c_str());
                    ImGui::PopTextWrapPos();
                }
                ImGui::TextColored(kDim, "Ctrl+F10 opens and closes this screen.");
            }
            ImGui::End();
            break;
        case Page::ConfirmStart:
            if (begin_panel("##confirm", 32, 0)) {
                title("Start the benchmark?");
                ImGui::PushTextWrapPos(g_unit * 30);
                ImGui::TextColored(kWarning, "Unsaved progress will be lost.");
                ImGui::TextUnformatted(
                    "The game returns to the title screen, loads the benchmark scene from the third save slot, measures "
                    "for about two minutes and stays on the title screen. Your saves and settings are copied first and "
                    "restored afterwards.");
                ImGui::Spacing();
                ImGui::TextUnformatted("Then do not touch the keyboard, mouse or gamepad. Esc stops the benchmark.");
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                focus_first(m);
                if (button("Cancel")) action = Action::Close;  // the default: Enter by mistake starts nothing
                ImGui::SameLine();
                if (button("Start")) action = Action::Start;
            }
            ImGui::End();
            break;
        case Page::Results:
            action = results(m);
            break;
        case Page::Message:
            if (begin_panel("##message", 32, 0)) {
                title(m.message_title.c_str());
                ImGui::PushTextWrapPos(g_unit * 30);
                ImGui::TextUnformatted(m.message.c_str());
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                focus_first(m);
                if (button("Close")) action = Action::Close;
            }
            ImGui::End();
            break;
    }
    if (back && action == Action::None) action = Action::Close;
    return action;
}

void draw_hud(const Hud& hud) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    // Top right, below the corner where driver and capture tools draw their counters.
    ImGui::SetNextWindowPos(ImVec2(display.x - g_unit, display.y * 0.17f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(g_unit * 17, 0));
    ImGui::SetNextWindowBgAlpha(0.65f);
    if (ImGui::Begin("##hud", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav)) {
        ImGui::PushTextWrapPos(g_unit * 16);
        ImGui::TextColored(kAccent, "%s", hud.title.c_str());
        if (!hud.segment.empty()) ImGui::TextUnformatted(hud.segment.c_str());
        if (hud.fraction >= 0) ImGui::ProgressBar(hud.fraction, ImVec2(g_unit * 15.5f, g_unit * 0.45f), "");
        if (hud.fps > 0) ImGui::Text("%.0f FPS", hud.fps);
        if (!hud.hint.empty()) ImGui::TextColored(kDim, "%s", hud.hint.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

}  // namespace bench::ui
