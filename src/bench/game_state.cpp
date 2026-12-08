#include "bench/game_state.h"

#include <windows.h>

#include <cstdio>
#include <ctime>

#include "camera/camera.h"
#include "diag/log.h"
#include "fsr/control.h"

namespace bench::game_state {
namespace {

constexpr unsigned kCheckEvery = 30;

Signals g_last;
ScreenClassifier g_screen;
fsr_control::Totals g_before;
bool g_have_before = false;
unsigned long long g_frames = 0;

// Recorder.
FILE* g_file = nullptr;
std::string g_label;
LARGE_INTEGER g_start{};
unsigned long long g_recorded = 0;

std::wstring bench_dir() { return diag::directory() + L"nier_fsr_bench\\"; }

std::string read_label() {
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, (bench_dir() + L"mark.txt").c_str(), L"rb") == 0 && f) {
        char buffer[64] = {};
        const size_t n = std::fread(buffer, 1, sizeof(buffer) - 1, f);
        std::fclose(f);
        for (size_t i = 0; i < n; ++i) {
            const char c = buffer[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
                text += c;
            }
        }
    }
    return text;
}

void open_recording() {
    CreateDirectoryW(bench_dir().c_str(), nullptr);
    CreateDirectoryW((bench_dir() + L"states").c_str(), nullptr);
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &t);
    wchar_t name[64];
    wcsftime(name, 64, L"states_%Y-%m-%dT%H-%M-%S.csv", &local);
    const std::wstring path = bench_dir() + L"states\\" + name;
    if (_wfopen_s(&g_file, path.c_str(), L"wb") != 0 || !g_file) {
        g_file = nullptr;
        diag::log("bench: cannot create %ls", path.c_str());
        return;
    }
    std::fputs(csv_header().c_str(), g_file);
    QueryPerformanceCounter(&g_start);
    g_recorded = 0;
    diag::log("bench: recording game states to %ls", path.c_str());
}

void close_recording() {
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
        diag::log("bench: game state recording stopped (%llu frames)", g_recorded);
    }
}

}  // namespace

std::string csv_header() {
    return "t_s,ms,prepasses,blooms,dispatches,camera,continuous,x,y,z,fx,fy,fz,label\n";
}

std::string csv_line(double t_s, const Signals& s, const std::string& label) {
    char line[256];
    std::snprintf(line, sizeof(line), "%.4f,%.3f,%u,%u,%u,%d,%d,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%s\n", t_s, s.ms,
                  s.prepasses, s.blooms, s.dispatches, s.camera ? 1 : 0, s.continuous ? 1 : 0, s.position[0],
                  s.position[1], s.position[2], s.forward[0], s.forward[1], s.forward[2], label.c_str());
    return line;
}

const Signals& last() { return g_last; }
const ScreenClassifier& screen() { return g_screen; }

void on_present(double ms) {
    // Counters since the previous Present. The scene camera of this frame is still "pending" here: camera::end_frame
    // runs after us in the Present hook.
    const fsr_control::Totals now = fsr_control::totals();
    Signals s;
    s.ms = ms;
    if (g_have_before) {
        s.prepasses = static_cast<unsigned>(now.prepasses - g_before.prepasses);
        s.blooms = static_cast<unsigned>(now.blooms - g_before.blooms);
        s.dispatches = static_cast<unsigned>(now.dispatches - g_before.dispatches);
    }
    g_before = now;
    g_have_before = true;
    camera::Motion motion;
    if (camera::recording_motion(motion)) {
        s.camera = true;
        s.continuous = motion.continuous;
        for (int i = 0; i < 3; ++i) {
            s.position[i] = motion.position[i];
            s.forward[i] = motion.forward[i];
        }
    }
    g_last = s;
    FrameSignals frame;
    frame.ms = s.ms;
    frame.scene = s.prepasses > 0 && s.camera;
    frame.continuous = s.continuous;
    for (int i = 0; i < 3; ++i) {
        frame.position[i] = s.position[i];
        frame.forward[i] = s.forward[i];
    }
    const Screen before = g_screen.screen();
    g_screen.feed(frame);
    if (g_screen.screen() != before) {
        diag::log("bench: screen %s -> %s at (%.1f %.1f %.1f)", screen_name(before), screen_name(g_screen.screen()),
                  frame.position[0], frame.position[1], frame.position[2]);
    }

    if (++g_frames % kCheckEvery == 0) {
        const bool wanted = GetFileAttributesW((bench_dir() + L"record_states.flag").c_str()) != INVALID_FILE_ATTRIBUTES;
        if (wanted && !g_file) {
            open_recording();
        } else if (!wanted && g_file) {
            close_recording();
        }
        if (g_file) {
            g_label = read_label();
        }
    }
    if (g_file) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        const double seconds = static_cast<double>(t.QuadPart - g_start.QuadPart) / static_cast<double>(f.QuadPart);
        std::fputs(csv_line(seconds, s, g_label).c_str(), g_file);
        if (++g_recorded % 600 == 0) {
            std::fflush(g_file);  // NieR does not run clean-up at exit: keep the file usable
        }
    }
}

}  // namespace bench::game_state
