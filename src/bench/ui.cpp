#include "bench/ui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "imgui.h"

namespace bench::ui {
namespace {

// In the manner of the game's menus: parchment, dark brown ink, thin lines, small squares, the chosen entry inverted.
// Drawn from scratch: no game asset.
const ImVec4 kText(0.27f, 0.25f, 0.21f, 1.0f);       // ink
const ImVec4 kDim(0.42f, 0.40f, 0.33f, 1.0f);
const ImVec4 kPanel(0.82f, 0.80f, 0.71f, 0.97f);     // parchment
const ImVec4 kLine(0.27f, 0.25f, 0.21f, 0.45f);
const ImVec4 kRaised(0.73f, 0.70f, 0.61f, 1.0f);
const ImVec4 kAccent(0.35f, 0.32f, 0.26f, 1.0f);
const ImVec4 kBetter(0.20f, 0.42f, 0.18f, 1.0f);
const ImVec4 kWorse(0.62f, 0.20f, 0.14f, 1.0f);
const ImVec4 kWarning(0.55f, 0.27f, 0.08f, 1.0f);

ImU32 faded(const ImVec4& colour, float alpha) {
    return ImGui::GetColorU32(ImVec4(colour.x, colour.y, colour.z, colour.w * alpha));
}

float g_unit = 20.0f;  // font size in pixels: every size is a multiple of it

bool button(const char* label, bool enabled = true, float width = 14.0f, bool chosen = false) {
    ImGui::BeginDisabled(!enabled);
    ImGui::PushID(label);
    const bool pressed = ImGui::Button("##button", ImVec2(g_unit * width, g_unit * 1.8f));
    const bool lit = chosen || (enabled && (ImGui::IsItemHovered() || ImGui::IsItemFocused()));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (lit) draw->AddRectFilled(min, max, ImGui::GetColorU32(kText));
    const ImU32 ink = ImGui::GetColorU32(lit ? kPanel : kText);  // GetColorU32 fades disabled entries
    const float square = g_unit * 0.42f;
    const ImVec2 mark(min.x + g_unit * 0.55f, (min.y + max.y - square) * 0.5f);
    draw->AddRectFilled(mark, ImVec2(mark.x + square, mark.y + square), ink);
    const char* end = label;
    while (*end && !(end[0] == '#' && end[1] == '#')) ++end;
    draw->AddText(ImVec2(min.x + g_unit * 1.5f, (min.y + max.y - ImGui::GetTextLineHeight()) * 0.5f), ink, label, end);
    ImGui::PopID();
    ImGui::EndDisabled();
    return pressed;
}

// Letters spread apart, over their own faint shadow.
void spaced(ImDrawList* draw, ImVec2 at, const char* text, float size, float gap, ImU32 ink, ImU32 shadow) {
    ImFont* font = ImGui::GetFont();
    for (int pass = 0; pass < 2; ++pass) {
        float x = at.x;
        const float off = pass == 0 ? size * 0.09f : 0.0f;
        for (const char* c = text; *c;) {
            const char* next = c + 1;
            while ((*next & 0xC0) == 0x80) ++next;  // UTF-8 continuation
            draw->AddText(font, size, ImVec2(x + off, at.y + off), pass == 0 ? shadow : ink, c, next);
            x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, c, next).x + gap;
            c = next;
        }
    }
}

// The row of small marks the game's screens carry along their edges.
void marks(ImDrawList* draw, float left, float right, float y, ImU32 ink) {
    draw->AddLine(ImVec2(left, y), ImVec2(right, y), ink, 1.0f);
    for (float x = left; x < right; x += g_unit * 2.4f) {
        const float s = g_unit * 0.22f;
        draw->AddRectFilled(ImVec2(x, y + s), ImVec2(x + s, y + 2 * s), ink);
    }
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
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    std::string capitals = text;
    for (char& c : capitals) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const float size = g_unit * 1.5f;
    spaced(draw, at, capitals.c_str(), size, g_unit * 0.22f, ImGui::GetColorU32(kText), faded(kLine, 0.5f));
    float width = 0;
    for (const char* c = capitals.c_str(); *c; ++c) {
        width += ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, c, c + 1).x + g_unit * 0.22f;
    }
    ImGui::Dummy(ImVec2(width, size + g_unit * 0.3f));
    marks(draw, at.x, ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - g_unit * 0.9f, ImGui::GetCursorScreenPos().y,
          ImGui::GetColorU32(kLine));
    ImGui::Dummy(ImVec2(0, g_unit * 0.7f));
}

// The two numbers a player looks for first.
void headline(const report::Run& run) {
    double seconds = 0, mean = 0, low = 0;
    for (const report::Segment& s : run.segments) {
        seconds += s.seconds;
        mean += s.fps_mean * s.seconds;
        low += s.fps_p1_low * s.seconds;
    }
    if (seconds <= 0) return;
    const char* names[] = {"AVERAGE FPS", "1 % LOW FPS"};
    const double values[] = {mean / seconds, low / seconds};
    for (int i = 0; i < 2; ++i) {
        if (i) ImGui::SameLine(g_unit * 15);
        ImGui::BeginGroup();
        ImGui::TextColored(kDim, "%s", names[i]);
        ImGui::PushFont(nullptr, g_unit * 3.0f);
        ImGui::Text("%.0f", values[i]);
        ImGui::PopFont();
        ImGui::EndGroup();
    }
    ImGui::Spacing();
}

// "city_ruins" -> "City ruins": the identifiers of the acts are their names. The segment name is added only when a
// scene has several.
std::string pretty(const std::string& id) {
    std::string out = id;
    std::replace(out.begin(), out.end(), '_', ' ');
    if (!out.empty()) out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

std::string label(const report::Run& run, const report::Segment& s) {
    const auto same = std::count_if(run.segments.begin(), run.segments.end(),
                                    [&](const report::Segment& o) { return o.scene == s.scene; });
    return same > 1 ? pretty(s.scene) + ", " + pretty(s.name) : pretty(s.scene);
}

// Warning for a frame over 100 ms: says what the longest stutter was made of, when it was measured.
std::string long_frame_text(const report::Segment& s) {
    const report::Segment::Stutter* worst = nullptr;
    for (const report::Segment::Stutter& one : s.stutter_list) {
        if (!worst || one.ms > worst->ms) worst = &one;
    }
    char text[256];
    if (!worst || worst->cause.empty() || worst->cause == "unknown") {
        std::snprintf(text, sizeof(text), "a frame over 100 ms (cause not measured)");
    } else {
        const char* cause = worst->cause == "pipelines" ? "the game creating pipelines (shader compilation)"
                            : worst->cause == "game"    ? "the game's own work on the processor (loading as the "
                                                          "player moves, logic or a lock), not the graphics card"
                                                        : "waiting for the graphics card or the display";
        std::snprintf(text, sizeof(text), "a %.0f ms frame at %.1f s, from %s", worst->ms, worst->at_s, cause);
    }
    return text;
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
    headline(run);
    if (table("summary", {"Scene", "Average FPS", "1 % low", "Stutters/min", "Displayed FPS"})) {
        for (const report::Segment& s : run.segments) {
            ImGui::TableNextRow();
            cell("%s", label(run, s).c_str());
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
            if (flag == "long_frame" || flag == "shader_compilation_suspected") {
                ImGui::TextColored(kWarning, "%s: %s", label(run, s).c_str(), long_frame_text(s).c_str());
                continue;
            }
            ImGui::TextColored(kWarning, "%s: %s", label(run, s).c_str(),
                               flag == "too_short"     ? "too short for reliable percentiles"
                               : flag == "no_gpu_time" ? "no GPU time"
                                                       : flag.c_str());
        }
    }
    if (run.frame_generation) {
        ImGui::TextColored(kDim, "Displayed FPS is computed from the frames FSR was asked to generate.");
    }
    ImGui::Spacing();
    ImGui::TextWrapped("%s", describe_settings(run).c_str());
    ImGui::TextColored(kDim, "%s, driver %s, %s", run.gpu.c_str(), run.driver.c_str(), run.display.c_str());
    ImGui::TextColored(kDim, "%s, %s", run.os.c_str(), run.started.c_str());
}

void segment_picker(Model& m) {
    for (int i = 0; i < static_cast<int>(m.run.segments.size()); ++i) {
        if (i) ImGui::SameLine();
        ImGui::PushID(i);
        if (ImGui::RadioButton(label(m.run, m.run.segments[static_cast<size_t>(i)]).c_str(), m.segment == i)) {
            m.segment = i;
        }
        ImGui::PopID();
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
    char overlay[96];
    std::snprintf(overlay, sizeof(overlay), "frame time, ms (scale 0 to %.0f)", top);
    ImGui::PlotLines("##times", worst.data(), points, 0, overlay, 0.0f, top,
                     ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 8));
    if (!s.gpu_ms.empty()) {
        std::vector<float> gpu(static_cast<size_t>(points), 0.0f);
        const int n = static_cast<int>(s.gpu_ms.size());
        for (int i = 0; i < n; ++i) {
            float& bucket = gpu[static_cast<size_t>(static_cast<long long>(i) * points / n)];
            bucket = std::max(bucket, s.gpu_ms[static_cast<size_t>(i)]);
        }
        std::snprintf(overlay, sizeof(overlay), "GPU time of the same frames, ms (scale 0 to %.0f)", top);
        ImGui::PlotLines("##gpu", gpu.data(), points, 0, overlay, 0.0f, top,
                         ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 6));
    }
    // What the game did in the same frames: its own work, and pipelines it created (shader compilation).
    const auto worst_curve = [&](const std::vector<float>& values, const char* id, const char* name) {
        if (values.empty()) return;
        std::vector<float> curve(static_cast<size_t>(points), 0.0f);
        const int n = static_cast<int>(values.size());
        for (int i = 0; i < n; ++i) {
            float& bucket = curve[static_cast<size_t>(static_cast<long long>(i) * points / n)];
            bucket = std::max(bucket, values[static_cast<size_t>(i)]);
        }
        std::snprintf(overlay, sizeof(overlay), "%s, ms (scale 0 to %.0f)", name, top);
        ImGui::PlotLines(id, curve.data(), points, 0, overlay, 0.0f, top,
                         ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 5));
    };
    worst_curve(s.game_ms, "##game", "game work between two Presents");
    worst_curve(s.present_ms, "##present", "waiting inside Present (GPU or display)");
    worst_curve(s.pipeline_ms, "##pipelines", "pipeline creation (shader compilation)");
    // Frames per second, one point per second of the segment.
    std::vector<float> per_second;
    float sum = 0;
    int in_second = 0;
    for (float ms : s.frame_ms) {
        sum += ms;
        ++in_second;
        if (sum >= 1000) {
            per_second.push_back(1000.0f * in_second / sum);
            sum = 0;
            in_second = 0;
        }
    }
    if (per_second.size() > 1) {
        const float high = *std::max_element(per_second.begin(), per_second.end());
        std::snprintf(overlay, sizeof(overlay), "FPS second by second (%.0f to %.0f)",
                      *std::min_element(per_second.begin(), per_second.end()), high);
        ImGui::PlotLines("##fps", per_second.data(), static_cast<int>(per_second.size()), 0, overlay, 0.0f,
                         high * 1.15f, ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 6));
    }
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

// One curve of a sensor over the selected scene, with its lowest and highest value.
void sensor_curve(const char* name, const char* unit, const std::vector<float>& values, float scale = 1) {
    std::vector<float> shown;
    for (float v : values) {
        if (v >= 0) shown.push_back(v * scale);
    }
    if (shown.size() < 2) {
        ImGui::TextColored(kDim, "%s: not reported by this driver", name);
        return;
    }
    const float low = *std::min_element(shown.begin(), shown.end());
    const float high = *std::max_element(shown.begin(), shown.end());
    float sum = 0;
    for (float v : shown) sum += v;
    char overlay[128];
    std::snprintf(overlay, sizeof(overlay), "%s: lowest %.1f, mean %.1f, highest %.1f %s", name, low,
                  sum / static_cast<float>(shown.size()), high, unit);
    const float margin = std::max((high - low) * 0.25f, high * 0.02f);
    ImGui::PushID(name);
    ImGui::PlotLines("##sensor", shown.data(), static_cast<int>(shown.size()), 0, overlay, std::max(0.0f, low - margin),
                     high + margin, ImVec2(ImGui::GetContentRegionAvail().x, g_unit * 4.6f));
    ImGui::PopID();
}

void sensors(Model& m) {
    if (m.run.segments.empty()) return;
    segment_picker(m);
    const report::Segment& s = m.run.segments[static_cast<size_t>(m.segment)];
    sensor_curve("GPU temperature", "C", s.temp_s);
    sensor_curve("GPU clock", "MHz", s.mhz_s);
    sensor_curve("GPU power", "%", s.power_s);
    sensor_curve("Video memory", "GB", s.vram_s, 1.0f / 1024);
    sensor_curve("CPU load", "%", s.cpu_s);
    sensor_curve("Read from disk", "MB/s", s.io_s);
    ImGui::TextColored(kDim, "One reading a second, from Windows and the driver.");
}

// What the numbers of one scene say, in sentences.
std::vector<std::string> verdicts(const report::Run& run, const report::Segment& s) {
    std::vector<std::string> out;
    char line[192];
    // The GPU time is the span from the first to the last work of the frame: idle gaps are inside it.
    if (s.gpu_busy_share >= 0.9) {
        std::snprintf(line, sizeof(line), "Probably limited by the graphics card (its work spans %.0f %% of each "
                      "frame).", 100 * s.gpu_busy_share);
        out.push_back(line);
    } else if (s.gpu_busy_share >= 0 && s.gpu_busy_share < 0.75) {
        std::snprintf(line, sizeof(line), "Limited by the processor or a frame cap (graphics card work spans %.0f %%).",
                      100 * s.gpu_busy_share);
        out.push_back(line);
    }
    if (s.stutters > 0 && s.stutters_pipeline >= 0) {
        const int known = s.stutters_pipeline + s.stutters_game + s.stutters_present;
        if (known > 0) {
            const char* main = s.stutters_pipeline >= s.stutters_game && s.stutters_pipeline >= s.stutters_present
                                   ? "shader compilation (the game created pipelines during the frame)"
                               : s.stutters_game >= s.stutters_present
                                   ? "the game's own work (processor: loading, logic or a lock)"
                                   : "waiting for the graphics card or the display";
            std::snprintf(line, sizeof(line), "Stutters mostly from %s: %d of %d.", main,
                          std::max({s.stutters_pipeline, s.stutters_game, s.stutters_present}), s.stutters);
            out.push_back(line);
        }
    }
    if (s.pipelines_created > 0) {
        std::snprintf(line, sizeof(line), "The game created %d pipelines while measured (%.0f ms in all).",
                      s.pipelines_created, s.pipeline_ms_total);
        out.push_back(line);
    }
    if (s.fps_mean > 0 && s.fps_p1_low < 0.6 * s.fps_mean) {
        std::snprintf(line, sizeof(line), "Uneven: the slowest 1 %% of frames run at %.0f %% of the average.",
                      100 * s.fps_p1_low / s.fps_mean);
        out.push_back(line);
    }
    if (s.stutters_per_min >= 5) {
        std::snprintf(line, sizeof(line), "%d stutters (%.0f a minute), longest frame %.0f ms.", s.stutters,
                      s.stutters_per_min, s.frame_max);
        out.push_back(line);
    }
    if (run.vram_total_mb > 0 && s.vram_peak > 0.9 * run.vram_total_mb) {
        std::snprintf(line, sizeof(line), "Video memory nearly full (%.1f of %.1f GB).", s.vram_peak / 1024,
                      run.vram_total_mb / 1024);
        out.push_back(line);
    }
    if (s.gpu_temp >= 85) {
        std::snprintf(line, sizeof(line), "Hot graphics card (%.0f C): the clock may drop.", s.gpu_temp);
        out.push_back(line);
    }
    if (!s.threads.empty() && s.threads[0].cpu_percent >= 85) {
        std::snprintf(line, sizeof(line), "One processor thread is nearly full (%.0f %% of a core).",
                      s.threads[0].cpu_percent);
        out.push_back(line);
    }
    if (out.empty()) out.push_back("Nothing stands out.");
    return out;
}

void system_page(const report::Run& run) {
    if (table("system", {"Computer", ""})) {
        const auto row = [](const char* name, const std::string& value) {
            ImGui::TableNextRow();
            cell("%s", name);
            cell("%s", value.empty() ? "-" : value.c_str());
        };
        const auto number = [&](const char* name, const char* format, double value) {
            char text[64] = {};
            if (value > 0) std::snprintf(text, sizeof(text), format, value);
            row(name, text);
        };
        row("Graphics card", run.gpu);
        number("Video memory", "%.1f GB", run.vram_total_mb / 1024);
        row("Graphics driver", run.driver);
        row("Processor", run.cpu);
        number("Processor threads", "%.0f", run.cpu_threads);
        number("Memory", "%.1f GB", run.ram_gb);
        row("Display", run.display);
        row("Windows", run.os);
        row("Upscaler", run.fsr ? "FSR " + run.upscaler + ", " + run.mode : std::string("off"));
        number("Sharpness", "%.0f %%", run.sharpness);
        row("Frame generation", !run.frame_generation ? "off" : !run.fsr && run.fast_frame_generation ? "on, fast" : "on");
        row("Reactive mask", run.reactive_mask ? "on" : "off");
        row("Object velocity", run.object_velocity ? "on" : "off");
        row("Lighter shadow models", run.lean_meshes ? "on" : "off");
        row("Smoother map loading", run.smooth_loading ? "on" : "off");
        row("Single-pass shadows", run.shadow_once ? "on" : "off");
        row("Skip empty controller slots", run.empty_pads ? "on" : "off");
        row("60 FPS jump control", run.jump_control ? "on" : "off");
        row("Even motion steps", run.even_steps ? "on" : "off");
        row("Skip repeated commands", run.skip_repeats ? "on" : "off");
        row("60 FPS button memory", run.press_memory ? "on" : "off");
        number("NAMS render scale", "%.2fx", run.render_scale);
        row("NAMS version", run.nams_version);
        row("Plugin version", run.plugin_version);
        row("game.bin (SHA-256)", run.game_bin_sha256.substr(0, 16));
        row("Plugin file (SHA-256)", run.nier_fsr_sha256.substr(0, 16));
        row("Run", run.run_id + ", " + run.started);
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
        if (table("compare", {"Scene", "FPS now", "FPS then", "Change", "1 % low change"})) {
            for (const report::Segment& s : m.run.segments) {
                const report::History* other = nullptr;
                for (const report::History& h : m.history) {
                    if (h.run_id == chosen && h.started == started && h.scene == s.scene && h.segment == s.name) {
                        other = &h;
                    }
                }
                ImGui::TableNextRow();
                cell("%s", label(m.run, s).c_str());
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
    if (table("history", {"Run", "Scene", "FPS", "1 % low", "Upscaler", "Mode", "Frame gen."},
              ImGui::GetContentRegionAvail().y)) {
        for (int i = 0; i < static_cast<int>(m.history.size()); ++i) {
            const report::History& h = m.history[static_cast<size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            if (ImGui::Selectable(h.started.c_str(), m.compare == i,
                                  ImGuiSelectableFlags_SpanAllColumns)) {
                m.compare = i;
            }
            ImGui::PopID();
            cell("%s", pretty(h.scene).c_str());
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
    for (const report::Segment& s : m.run.segments) {
        ImGui::TextColored(kAccent, "%s", label(m.run, s).c_str());
        for (const std::string& line : verdicts(m.run, s)) {
            ImGui::Bullet();
            ImGui::TextWrapped("%s", line.c_str());
        }
    }
    ImGui::Spacing();
    if (table("limits", {"Scene", "Limited by", "GPU busy", "GPU C", "GPU MHz", "GPU power %", "CPU %", "Load s"})) {
        for (const report::Segment& s : m.run.segments) {
            ImGui::TableNextRow();
            cell("%s", label(m.run, s).c_str());
            cell("%s", s.gpu_busy_share < 0      ? "-"
                       : s.gpu_busy_share >= 0.9 ? "GPU"
                       : s.gpu_busy_share < 0.75 ? "CPU or cap"
                                                 : "both");
            measured(s.gpu_busy_share < 0 ? -1 : 100 * s.gpu_busy_share, "%.0f %%");
            measured(s.gpu_temp, "%.0f");
            measured(s.gpu_mhz, "%.0f");
            measured(s.gpu_power, "%.0f");
            measured(s.cpu_percent, "%.0f");
            measured(s.load_s, "%.1f");
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (table("stutters", {"Scene", "Stutters", "Shaders", "Game work", "GPU or display", "Unknown",
                           "Pipelines made", "Pipeline ms", "Game ms", "Present ms"})) {
        for (const report::Segment& s : m.run.segments) {
            ImGui::TableNextRow();
            cell("%s", label(m.run, s).c_str());
            cell("%d", s.stutters);
            measured(s.stutters_pipeline, "%.0f");
            measured(s.stutters_game, "%.0f");
            measured(s.stutters_present, "%.0f");
            measured(s.stutters_unknown, "%.0f");
            measured(s.pipelines_created, "%.0f");
            measured(s.pipeline_ms_total, "%.0f");
            measured(s.game_ms_mean, "%.2f");
            measured(s.present_ms_mean, "%.2f");
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (table("worst", {"Scene", "At s", "Frame ms", "Game ms", "Present ms", "Pipelines", "Pipeline ms", "Cause"})) {
        for (const report::Segment& s : m.run.segments) {
            std::vector<report::Segment::Stutter> worst = s.stutter_list;
            std::sort(worst.begin(), worst.end(), [](const auto& a, const auto& b) { return a.ms > b.ms; });
            if (worst.size() > 5) worst.resize(5);
            for (const report::Segment::Stutter& st : worst) {
                ImGui::TableNextRow();
                cell("%s", label(m.run, s).c_str());
                cell("%.1f", st.at_s);
                cell("%.0f", st.ms);
                measured(st.game_ms, "%.1f");
                measured(st.present_ms, "%.1f");
                cell("%d", st.pipelines);
                cell("%.1f", st.pipeline_ms);
                cell("%s", st.cause == "pipelines" ? "shaders" : st.cause == "game" ? "game work"
                           : st.cause == "present" ? "GPU or display" : "unknown");
            }
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (table("details", {"Scene", "Seconds", "GPU ms", "FSR ms", "VRAM peak MB", "VRAM mean MB", "Process MB"})) {
        for (const report::Segment& s : m.run.segments) {
            ImGui::TableNextRow();
            cell("%s", label(m.run, s).c_str());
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
    if (table("pacing", {"Scene", "Frames", "0.1 % low", "Frame-to-frame ms", "Over 1.5x median", "GPU 99th ms",
                         "GPU max ms", "VRAM shared MB", "GPU memory MHz"})) {
        for (const report::Segment& s : m.run.segments) {
            ImGui::TableNextRow();
            cell("%s", label(m.run, s).c_str());
            cell("%d", s.frames);
            cell("%.1f", s.fps_p01_low);
            measured(s.pacing_diff_ms, "%.2f");
            measured(s.share_over_1_5x < 0 ? -1 : 100 * s.share_over_1_5x, "%.1f %%");
            measured(s.gpu_p99, "%.2f");
            measured(s.gpu_max, "%.2f");
            measured(s.vram_nonlocal_peak, "%.0f");
            measured(s.gpu_memory_mhz, "%.0f");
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

// The page behind the menu: parchment, faint construction lines, the rows of small marks at the top and bottom.
void backdrop(ImDrawList* draw, const ImVec2& size) {
    draw->AddRectFilled(ImVec2(0, 0), size, ImGui::GetColorU32(ImVec4(kPanel.x, kPanel.y, kPanel.z, 1.0f)));
    const ImU32 faint = faded(kText, 0.07f);
    draw->AddCircle(ImVec2(size.x * 0.13f, size.y * 0.30f), size.y * 0.52f, faint, 128, 2.0f);
    draw->AddCircle(ImVec2(size.x * 0.13f, size.y * 0.30f), size.y * 0.55f, faint, 128, 1.0f);
    draw->AddCircle(ImVec2(size.x * 0.92f, size.y * 0.95f), size.y * 0.45f, faint, 128, 2.0f);
    for (int i = 0; i < 3; ++i) {
        const float x = size.x * (0.30f + 0.17f * static_cast<float>(i));
        draw->AddLine(ImVec2(x, size.y * 0.08f), ImVec2(x + size.y * 0.75f, size.y * 0.92f), faint, 1.0f);
    }
    marks(draw, 0, size.x, g_unit * 1.4f, ImGui::GetColorU32(kLine));
    marks(draw, 0, size.x, size.y - g_unit * 2.0f, ImGui::GetColorU32(kLine));
}

// A dark bar with a square and spread capitals, as over the game's panels.
void header_bar(ImDrawList* draw, ImVec2 min, float width, const char* text) {
    const float height = g_unit * 2.0f;
    draw->AddRectFilled(min, ImVec2(min.x + width, min.y + height), ImGui::GetColorU32(kText));
    const float s = g_unit * 0.6f;
    draw->AddRectFilled(ImVec2(min.x + g_unit * 0.7f, min.y + (height - s) * 0.5f),
                        ImVec2(min.x + g_unit * 0.7f + s, min.y + (height + s) * 0.5f), ImGui::GetColorU32(kPanel));
    spaced(draw, ImVec2(min.x + g_unit * 2.0f, min.y + g_unit * 0.45f), text, g_unit * 1.05f, g_unit * 0.2f,
           ImGui::GetColorU32(kPanel), ImGui::GetColorU32(kText));
}

void overview() {
    ImGui::TextWrapped(
        "Six scenes of the game play by themselves with the settings you have now, then the results appear here. "
        "About five minutes. No save is needed.");
    ImGui::Spacing();
    if (table("acts", {"Scene", "What it measures"})) {
        const char* acts[][2] = {{"City ruins", "Open view, distant geometry and foliage"},
                                 {"Amusement park", "Dusk light, foliage and haze"},
                                 {"Desert camp", "Calm scene, the baseline"},
                                 {"Over the sea", "Flight and dense projectiles"},
                                 {"Eve", "Boss fight, debris and particles"},
                                 {"Flooded city", "Colossal machine, water and explosions"}};
        for (const auto& act : acts) {
            ImGui::TableNextRow();
            cell("%s", act[0]);
            cell("%s", act[1]);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextColored(kDim, "During the benchmark, leave the keyboard and mouse alone. Esc, or holding Start, stops it.");
}

// The menu itself: entries on the left, their page in a panel on the right, a help line at the bottom.
Action screen(Model& m) {
    Action action = Action::None;
    const bool showing_results = m.page == Page::Results;
    if (showing_results && m.has_run) {
        if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) {
            m.tab = (m.tab + 1) % kTabs;
            m.focus = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) {
            m.tab = (m.tab + kTabs - 1) % kTabs;
            m.focus = true;
        }
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool open = ImGui::Begin("##screen", nullptr,
                                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    if (open) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        backdrop(draw, size);
        const float margin = g_unit * 4.0f, top = g_unit * 3.4f;
        spaced(draw, ImVec2(margin, top), "BENCHMARK", g_unit * 3.0f, g_unit * 0.45f, ImGui::GetColorU32(kText),
               faded(kLine, 0.55f));

        const float list_width = g_unit * 17.0f, body = top + g_unit * 5.6f;
        const float bottom = size.y - g_unit * 7.5f;
        draw->AddRectFilled(ImVec2(margin - g_unit * 1.3f, body), ImVec2(margin - g_unit * 0.8f, bottom),
                            faded(kText, 0.25f));
        const char* help = "Run the benchmark with the current settings.";
        const char* names[kTabs] = {"Summary", "Frame times", "Sensors", "Diagnosis", "System", "History"};
        const char* helps[kTabs] = {"Frame rate of each scene in the last run.",
                                    "Every frame of a scene: stutters stand out.",
                                    "Temperature, clock, power, memory and processor load, second by second.",
                                    "What limits each scene, with every measured number.",
                                    "The computer and the settings of this run.", "Compare with earlier runs."};
        int row = 0;
        const auto entry = [&](const char* text, bool chosen, bool enabled, const char* about) {
            const ImVec2 at(margin + g_unit, body + g_unit * 2.7f * static_cast<float>(row++));
            ImGui::SetCursorPos(at);
            const bool pressed = button(text, enabled, 15.0f, chosen);
            if (chosen || ImGui::IsItemFocused() || ImGui::IsItemHovered()) {
                help = about;
                const float y = at.y + g_unit * 0.9f;
                draw->AddTriangleFilled(ImVec2(at.x - g_unit * 0.8f, y - g_unit * 0.4f),
                                        ImVec2(at.x - g_unit * 0.2f, y),
                                        ImVec2(at.x - g_unit * 0.8f, y + g_unit * 0.4f), ImGui::GetColorU32(kText));
            }
            return pressed;
        };
        if (!showing_results) focus_first(m);
        if (entry("Run benchmark", false, m.start_blocked.empty(), "Run the benchmark with the current settings.")) {
            action = Action::AskStart;
        }
        if (showing_results && m.has_run) {
            for (int i = 0; i < kTabs; ++i) {
                if (m.tab == i) focus_first(m);
                if (entry(names[i], m.tab == i, true, helps[i])) m.tab = i;
            }
        } else if (entry("Results", false, true, "The results of the last run, and earlier ones.")) {
            action = Action::ShowResults;
        }
        if (entry("Back", false, true, "Close this screen.")) action = Action::Close;

        const ImVec2 panel(margin + list_width + g_unit * 4.0f, body);
        const float width = size.x - panel.x - margin;
        const char* titles[kTabs] = {"SUMMARY", "FRAME TIMES", "SENSORS", "DIAGNOSIS", "SYSTEM", "HISTORY"};
        const char* heading = !showing_results ? "OVERVIEW" : !m.has_run ? "NO RESULTS" : titles[m.tab % kTabs];
        header_bar(draw, panel, width, heading);
        draw->AddRectFilled(ImVec2(panel.x, panel.y + g_unit * 2.0f), ImVec2(panel.x + width, bottom),
                            faded(kRaised, 0.35f));
        ImGui::SetCursorPos(ImVec2(panel.x + g_unit, panel.y + g_unit * 3.0f));
        ImGui::BeginChild("##page", ImVec2(width - g_unit * 2.0f, bottom - panel.y - g_unit * 3.8f),
                          ImGuiChildFlags_NavFlattened);
        if (!showing_results) {
            overview();
            if (!m.start_blocked.empty()) ImGui::TextColored(kWarning, "%s", m.start_blocked.c_str());
        } else if (!m.has_run) {
            ImGui::TextUnformatted("No results yet.");
        } else {
            if (m.tab == 0) summary(m.run);
            if (m.tab == 1) frame_times(m);
            if (m.tab == 2) sensors(m);
            if (m.tab == 3) details(m);
            if (m.tab == 4) system_page(m.run);
            if (m.tab == 5) history(m);
        }
        ImGui::EndChild();

        const float line = size.y - g_unit * 5.6f;
        draw->AddRect(ImVec2(margin - g_unit * 1.3f, line), ImVec2(size.x - margin, line + g_unit * 2.8f),
                      ImGui::GetColorU32(kLine));
        draw->AddRectFilled(ImVec2(margin - g_unit * 1.3f, line), ImVec2(margin - g_unit * 0.8f, line + g_unit * 2.8f),
                            ImGui::GetColorU32(kText));
        draw->AddText(ImVec2(margin, line + g_unit * 0.85f), ImGui::GetColorU32(kText), help);
        const char* keys = showing_results ? "Enter / A: confirm    Tab / LB RB: tabs    Esc / B: back"
                                           : "Enter / A: confirm    Esc / B: back";
        const float keys_width = ImGui::CalcTextSize(keys).x;
        draw->AddText(ImVec2(size.x - margin - g_unit - keys_width, line + g_unit * 0.85f), ImGui::GetColorU32(kDim),
                      keys);
    }
    ImGui::End();
    return action;
}

// The game's "SYSTEM MESSAGE" box.
bool begin_message(const char* name, float width_units) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), display, IM_COL32(20, 18, 14, 170));
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(g_unit * width_units, 0));
    const bool open = ImGui::Begin(name, nullptr,
                                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    if (open) {
        header_bar(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), g_unit * width_units, "SYSTEM MESSAGE");
        ImGui::Dummy(ImVec2(0, g_unit * 2.2f));
        ImGui::PushTextWrapPos(g_unit * (width_units - 1.0f));
    }
    return open;
}

}  // namespace

void apply_style(float display_height) {
    g_unit = std::round(std::clamp(display_height / 1080.0f, 0.75f, 2.5f) * 18.0f);
    ImGuiStyle style;
    ImGui::StyleColorsLight(&style);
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
    c[ImGuiCol_ButtonHovered] = ImVec4(0.62f, 0.59f, 0.50f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.52f, 0.49f, 0.41f, 1.0f);
    c[ImGuiCol_FrameBg] = kRaised;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_Header] = ImVec4(0.66f, 0.63f, 0.54f, 1.0f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_CheckMark] = kAccent;
    c[ImGuiCol_PlotLines] = kAccent;
    c[ImGuiCol_PlotHistogram] = kAccent;
    c[ImGuiCol_NavCursor] = kText;
    c[ImGuiCol_TableHeaderBg] = kRaised;
    c[ImGuiCol_TableRowBg] = c[ImGuiCol_TableRowBgAlt] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableBorderLight] = ImVec4(kLine.x, kLine.y, kLine.z, 0.25f);
    ImGui::GetStyle() = style;
}

Action draw(Model& m) {
    Action action = Action::None;
    if (m.page == Page::Hidden) return action;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    switch (m.page) {
        case Page::Hidden:
            break;
        case Page::Home:
        case Page::Results:
            action = screen(m);
            break;
        case Page::ConfirmStart:
            if (begin_message("##confirm", 34)) {
                ImGui::TextUnformatted("Unsaved game data will be lost. Start the benchmark?");
                ImGui::TextColored(kDim, "Do not touch anything while it runs. Esc stops it.");
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                focus_first(m);
                if (button("Cancel", true, 15)) action = Action::Close;  // the default: Enter by mistake starts nothing
                ImGui::SameLine();
                if (button("Start", true, 15)) action = Action::Start;
            }
            ImGui::End();
            break;
        case Page::Message:
            if (begin_message("##message", 34)) {
                ImGui::TextColored(kWarning, "%s", m.message_title.c_str());
                ImGui::TextUnformatted(m.message.c_str());
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                focus_first(m);
                if (button("Close", true, 15)) action = Action::Close;
            }
            ImGui::End();
            break;
    }
    if (back && action == Action::None) action = Action::Close;
    return action;
}

// Over the whole picture while an act loads: the game's loading screen and its own cuts are never seen.
void draw_cover(const Hud& hud) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(0, 0), display, IM_COL32(24, 22, 18, 255));
    const ImU32 ink = ImGui::GetColorU32(kPanel), soft = faded(kPanel, 0.35f);
    marks(draw, 0, display.x, g_unit * 1.4f, soft);
    marks(draw, 0, display.x, display.y - g_unit * 2.0f, soft);
    const auto centred = [&](float y, float size, float gap, const std::string& text, ImU32 colour) {
        float width = -gap;
        for (const char c : text) {
            width += ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, &c, &c + 1).x + gap;
        }
        spaced(draw, ImVec2((display.x - width) * 0.5f, y), text.c_str(), size, gap, colour, faded(kPanel, 0.12f));
    };
    char act[32] = "BENCHMARK";
    if (hud.act > 0) std::snprintf(act, sizeof(act), "ACT %d / %d", hud.act, hud.acts);
    std::string capitals = hud.title;
    for (char& c : capitals) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    centred(display.y * 0.40f, g_unit * 1.1f, g_unit * 0.3f, act, soft);
    centred(display.y * 0.45f, g_unit * 3.0f, g_unit * 0.55f, capitals, ink);
    draw->AddLine(ImVec2(display.x * 0.33f, display.y * 0.53f), ImVec2(display.x * 0.67f, display.y * 0.53f), soft);
    centred(display.y * 0.55f, g_unit * 1.1f, g_unit * 0.05f, hud.card_line, ink);
}

void draw_card(const Hud& hud) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float top = display.y * 0.68f, height = g_unit * 6.2f;
    const float left = display.x * 0.12f, right = display.x * 0.88f;
    draw->AddRectFilled(ImVec2(0, top), ImVec2(display.x, top + height), faded(kPanel, 0.92f));
    marks(draw, 0, display.x, top - g_unit * 0.5f, ImGui::GetColorU32(kPanel));
    marks(draw, 0, display.x, top + height + g_unit * 0.1f, ImGui::GetColorU32(kPanel));
    char act[32];
    std::snprintf(act, sizeof(act), "ACT %d / %d", hud.act, hud.acts);
    draw->AddText(ImGui::GetFont(), g_unit, ImVec2(left, top + g_unit * 0.7f), ImGui::GetColorU32(kDim), act);
    std::string capitals = hud.title;
    for (char& c : capitals) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    spaced(draw, ImVec2(left, top + g_unit * 1.9f), capitals.c_str(), g_unit * 2.2f, g_unit * 0.35f,
           ImGui::GetColorU32(kText), faded(kLine, 0.5f));
    draw->AddLine(ImVec2(left, top + g_unit * 4.4f), ImVec2(right, top + g_unit * 4.4f), ImGui::GetColorU32(kLine));
    draw->AddText(ImGui::GetFont(), g_unit * 1.1f, ImVec2(left, top + g_unit * 4.7f), ImGui::GetColorU32(kText),
                  hud.card_line.c_str());
}

void draw_hud(const Hud& hud) {
    if (hud.cover) {
        // Everything drawn by the cover is faded together.
        ImDrawList* list = ImGui::GetForegroundDrawList();
        const int first = list->VtxBuffer.Size;
        draw_cover(hud);
        if (hud.cover_alpha < 1) {
            for (int i = first; i < list->VtxBuffer.Size; ++i) {
                ImU32& colour = list->VtxBuffer[i].col;
                const ImU32 alpha = static_cast<ImU32>(((colour >> IM_COL32_A_SHIFT) & 0xFF) * hud.cover_alpha);
                colour = (colour & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
            }
        }
        return;
    }
    if (hud.card) draw_card(hud);
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    // Top right, below the corner where driver and capture tools draw their counters.
    ImGui::SetNextWindowPos(ImVec2(display.x - g_unit, display.y * 0.17f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(g_unit * 17, 0));
    ImGui::SetNextWindowBgAlpha(0.88f);
    if (ImGui::Begin("##hud", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav)) {
        ImGui::PushTextWrapPos(g_unit * 16);
        ImGui::TextColored(kAccent, "%s", hud.title.c_str());
        if (!hud.segment.empty()) ImGui::TextUnformatted(hud.segment.c_str());
        if (hud.fraction >= 0) ImGui::ProgressBar(hud.fraction, ImVec2(g_unit * 15.5f, g_unit * 0.45f), "");
        if (hud.fps > 0) {
            if (hud.frame_ms > 0) {
                ImGui::Text("%.0f FPS  %.1f ms", hud.fps, hud.frame_ms);
            } else {
                ImGui::Text("%.0f FPS", hud.fps);
            }
        }
        if (hud.curve && hud.curve_count > 0) {
            // Fixed scale (0 to 50 ms, 20 FPS) so that a hitch stands out instead of resizing the curve.
            ImGui::PushStyleColor(ImGuiCol_PlotLines, kAccent);
            ImGui::PlotLines("##frametimes", hud.curve, hud.curve_count, 0, nullptr, 0.0f, 50.0f,
                             ImVec2(g_unit * 15.5f, g_unit * 2.2f));
            ImGui::PopStyleColor();
        }
        if (hud.average_fps > 0) {
            ImGui::Text("Act: %.0f FPS average, %.0f FPS 1%% low", hud.average_fps, hud.low_fps);
        }
        if (hud.displayed_fps > 0 && hud.displayed_fps > hud.fps * 1.2f) {
            ImGui::TextColored(kDim, "Displayed with frame generation: %.0f FPS", hud.displayed_fps);
        }
        if (hud.fsr_ms >= 0) ImGui::TextColored(kDim, "FSR: %.2f ms per frame", hud.fsr_ms);
        if (!hud.pool.empty()) ImGui::TextColored(kDim, "%s", hud.pool.c_str());
        if (!hud.sensors.empty()) ImGui::TextColored(kDim, "%s", hud.sensors.c_str());
        if (!hud.hint.empty()) ImGui::TextColored(kDim, "%s", hud.hint.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

}  // namespace bench::ui
