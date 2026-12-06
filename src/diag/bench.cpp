#include "diag/bench.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

#include "diag/log.h"

namespace diag::bench {
namespace {

constexpr size_t kMaxFrames = 200000;  // environ 15 minutes à 200 images par seconde

std::vector<double> g_frames;
std::string g_label;
bool g_running = false;
unsigned g_calls = 0;

double percentile(const std::vector<double>& sorted, double fraction) {
    size_t index = static_cast<size_t>(fraction * static_cast<double>(sorted.size()));
    if (index >= sorted.size()) {
        index = sorted.size() - 1;
    }
    return sorted[index];
}

std::string read_label(const std::wstring& path) {
    std::string label;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") == 0 && file) {
        char text[40] = {};
        const size_t length = std::fread(text, 1, sizeof(text) - 1, file);
        std::fclose(file);
        for (size_t i = 0; i < length && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_'); ++i) {
            label += text[i];
        }
    }
    return label.empty() ? "segment" : label;
}

void write_line(const std::wstring& csv, const std::string& label, const Stats& s) {
    const bool created = GetFileAttributesW(csv.c_str()) == INVALID_FILE_ATTRIBUTES;
    FILE* file = nullptr;
    if (_wfopen_s(&file, csv.c_str(), L"ab") != 0 || !file) {
        diag::log("benchmark : impossible d'écrire %ls", csv.c_str());
        return;
    }
    if (created) {
        std::fputs("segment,images,secondes,fps_moyennes,fps_1pct,fps_01pct,pire_ms,a_coups\n", file);
    }
    std::fprintf(file, "%s,%u,%.2f,%.2f,%.2f,%.2f,%.2f,%u\n", label.c_str(), s.frames, s.seconds, s.average_fps,
                 s.low1_fps, s.low01_fps, s.worst_ms, s.hitches);
    std::fclose(file);
}

}  // namespace

Stats summarize(const std::vector<double>& frame_ms) {
    Stats s;
    if (frame_ms.empty()) {
        return s;
    }
    std::vector<double> sorted = frame_ms;
    std::sort(sorted.begin(), sorted.end());
    double total = 0;
    for (const double ms : frame_ms) {
        total += ms;
    }
    s.frames = static_cast<unsigned>(frame_ms.size());
    s.seconds = total / 1000.0;
    s.average_fps = total > 0 ? 1000.0 * static_cast<double>(frame_ms.size()) / total : 0;
    s.low1_fps = 1000.0 / percentile(sorted, 0.99);
    s.low01_fps = 1000.0 / percentile(sorted, 0.999);
    s.worst_ms = sorted.back();
    const double median = sorted[sorted.size() / 2];
    for (const double ms : frame_ms) {
        s.hitches += ms > 2 * median && ms > 12 ? 1 : 0;
    }
    return s;
}

void frame(double ms) {
    // Un appel par image : le fichier n'est regardé que de temps en temps.
    if (g_calls++ % 30 == 0) {
        const std::wstring flag = diag::directory() + L"nier_fsr_bench.flag";
        const bool present = GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (present && !g_running) {
            g_running = true;
            g_frames.clear();
            g_label = read_label(flag);
            diag::log("benchmark : segment « %s » commencé", g_label.c_str());
        } else if (!present && g_running) {
            g_running = false;
            const Stats s = summarize(g_frames);
            write_line(diag::directory() + L"nier_fsr_bench.csv", g_label, s);
            diag::log("benchmark : segment « %s » : %u images en %.1f s, %.1f FPS, 1%% bas %.1f, pire %.1f ms, %u à-coups",
                      g_label.c_str(), s.frames, s.seconds, s.average_fps, s.low1_fps, s.worst_ms, s.hitches);
            g_frames.clear();
        }
    }
    if (g_running && g_frames.size() < kMaxFrames) {
        g_frames.push_back(ms);
    }
}

}  // namespace diag::bench
