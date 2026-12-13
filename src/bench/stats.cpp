#include "bench/stats.h"

#include <algorithm>
#include <cmath>

namespace bench {
namespace {

constexpr double kLongFrameMs = 100.0;
constexpr double kStutterMinMs = 12.0;

struct Peak {
    double peak = -1, mean = -1;
};

Peak peak_mean(const std::vector<double>& samples) {
    Peak p;
    if (samples.empty()) {
        return p;
    }
    double sum = 0;
    p.peak = samples.front();
    for (const double v : samples) {
        sum += v;
        p.peak = std::max(p.peak, v);
    }
    p.mean = sum / static_cast<double>(samples.size());
    return p;
}

}  // namespace

double percentile(const std::vector<double>& sorted, double fraction) {
    if (sorted.empty()) {
        return 0;
    }
    size_t index = static_cast<size_t>(fraction * static_cast<double>(sorted.size()));
    if (index >= sorted.size()) {
        index = sorted.size() - 1;
    }
    return sorted[index];
}

Distribution distribution(std::vector<double> values) {
    Distribution d;
    if (values.empty()) {
        return d;
    }
    std::sort(values.begin(), values.end());
    double sum = 0;
    for (const double v : values) {
        sum += v;
    }
    d.count = static_cast<unsigned>(values.size());
    d.mean = sum / static_cast<double>(values.size());
    double squares = 0;
    for (const double v : values) {
        squares += (v - d.mean) * (v - d.mean);
    }
    d.stddev = values.size() > 1 ? std::sqrt(squares / static_cast<double>(values.size() - 1)) : 0;
    d.median = values[values.size() / 2];
    d.p99 = percentile(values, 0.99);
    d.p999 = percentile(values, 0.999);
    d.max = values.back();
    return d;
}

namespace {

double at(const std::vector<double>& v, size_t i) { return i < v.size() ? v[i] : -1; }

// Cause of each stutter: what took the extra time compared with an ordinary frame.
void classify_stutters(const SegmentData& data, size_t first, SegmentStats& s) {
    const size_t n = data.frame_ms.size();
    const bool timed = data.game_ms.size() == n && data.present_ms.size() == n;
    std::vector<double> game, present;
    double game_sum = 0, present_sum = 0;
    for (size_t i = first; timed && i < n; ++i) {
        if (data.game_ms[i] >= 0) game.push_back(data.game_ms[i]), game_sum += data.game_ms[i];
        if (data.present_ms[i] >= 0) present.push_back(data.present_ms[i]), present_sum += data.present_ms[i];
    }
    if (!game.empty()) s.game_ms_mean = game_sum / static_cast<double>(game.size());
    if (!present.empty()) s.present_ms_mean = present_sum / static_cast<double>(present.size());
    std::sort(game.begin(), game.end());
    std::sort(present.begin(), present.end());
    const double game_median = game.empty() ? 0 : game[game.size() / 2];
    const double present_median = present.empty() ? 0 : present[present.size() / 2];

    double t = 0;
    for (size_t i = 0; i < n; ++i) {
        t += data.frame_ms[i];
        if (i < first) continue;
        const double pipe = i < data.pipeline_ms.size() ? data.pipeline_ms[i] : 0;
        if (i < data.pipelines.size()) s.pipelines_created += data.pipelines[i];
        s.pipeline_ms_total += pipe;
        const double ms = data.frame_ms[i];
        if (!(ms > 2 * s.frame.median && ms >= kStutterMinMs)) continue;
        SegmentStats::Stutter st;
        st.at_s = (t - ms) / 1000.0;
        st.ms = ms;
        st.game_ms = at(data.game_ms, i);
        st.present_ms = at(data.present_ms, i);
        st.pipeline_ms = pipe;
        st.pipelines = i < data.pipelines.size() ? data.pipelines[i] : 0;
        const double extra = ms - s.frame.median;
        if (!timed || st.game_ms < 0 || st.present_ms < 0) {
            st.cause = "unknown";
            ++s.stutters_unknown;
        } else if (pipe >= 0.5 * extra) {
            st.cause = "pipelines";
            ++s.stutters_pipeline;
        } else if (st.game_ms - game_median >= st.present_ms - present_median) {
            st.cause = "game";
            ++s.stutters_game;
        } else {
            st.cause = "present";
            ++s.stutters_present;
        }
        s.stutter_list.push_back(st);
    }
    if (s.stutter_list.size() > 100) {
        std::vector<SegmentStats::Stutter> worst = s.stutter_list;
        std::nth_element(worst.begin(), worst.begin() + 99, worst.end(),
                         [](const auto& a, const auto& b) { return a.ms > b.ms; });
        const double limit = worst[99].ms;
        std::vector<SegmentStats::Stutter> kept;
        for (const auto& st : s.stutter_list) {
            if (st.ms >= limit && kept.size() < 100) kept.push_back(st);
        }
        s.stutter_list = std::move(kept);
    }
}

}  // namespace

bool looks_capped(const std::vector<double>& frame_ms) {
    constexpr std::ptrdiff_t kFrames = 30;
    if (static_cast<std::ptrdiff_t>(frame_ms.size()) < kFrames) {
        return false;
    }
    std::vector<double> last(frame_ms.end() - kFrames, frame_ms.end());
    std::nth_element(last.begin(), last.begin() + kFrames / 2, last.end());
    return std::fabs(last[kFrames / 2] - 1000.0 / 60.0) <= 0.5;
}

SegmentStats compute(const SegmentData& data) {
    SegmentStats s;
    s.frames_total = static_cast<unsigned>(data.frame_ms.size());
    s.fsr_cost_ms = data.fsr_cost_ms;

    // Warm-up: leading frames until their cumulated time reaches warmup_s.
    size_t first = 0;
    double elapsed = 0;
    while (first < data.frame_ms.size() && elapsed < data.warmup_s * 1000.0) {
        elapsed += data.frame_ms[first];
        ++first;
    }
    s.frames_warmup = static_cast<unsigned>(first);
    s.warmup_seconds = elapsed / 1000.0;
    const std::vector<double> measured(data.frame_ms.begin() + static_cast<std::ptrdiff_t>(first),
                                       data.frame_ms.end());
    s.frames_rendered = static_cast<unsigned>(measured.size());
    if (measured.size() < 2) {
        s.flags.push_back("too_short");
        return s;
    }

    s.frame = distribution(measured);
    const double total_ms = s.frame.mean * static_cast<double>(measured.size());
    s.seconds = total_ms / 1000.0;
    s.fps_mean = 1000.0 / s.frame.mean;
    s.fps_p1_low = 1000.0 / s.frame.p99;
    s.fps_p01_low = 1000.0 / s.frame.p999;

    double diff_sum = 0;
    unsigned over = 0;
    for (size_t i = 0; i < measured.size(); ++i) {
        const double ms = measured[i];
        s.stutters += ms > 2 * s.frame.median && ms >= kStutterMinMs ? 1 : 0;
        over += ms > 1.5 * s.frame.mean ? 1 : 0;
        if (i > 0) {
            diff_sum += std::fabs(ms - measured[i - 1]);
        }
    }
    s.stutters_per_min = s.seconds > 0 ? s.stutters * 60.0 / s.seconds : 0;
    classify_stutters(data, first, s);
    s.pacing_mean_abs_diff_ms = diff_sum / static_cast<double>(measured.size() - 1);
    s.pacing_share_over_1_5x = static_cast<double>(over) / static_cast<double>(measured.size());
    if (data.screen_ms.size() >= 10) {
        const std::vector<double>& screen = data.screen_ms;
        double sum = 0, diffs = 0;
        for (size_t i = 0; i < screen.size(); ++i) {
            sum += screen[i];
            if (i > 0) diffs += std::fabs(screen[i] - screen[i - 1]);
        }
        s.screen_count = static_cast<unsigned>(screen.size());
        s.screen_mean_ms = sum / static_cast<double>(screen.size());
        unsigned long_ones = 0;
        for (double ms : screen) long_ones += ms > 1.5 * s.screen_mean_ms ? 1 : 0;
        std::vector<double> sorted(screen);
        std::sort(sorted.begin(), sorted.end());
        s.screen_p99_ms = sorted[std::min(sorted.size() - 1, static_cast<size_t>(0.99 * static_cast<double>(sorted.size())))];
        s.screen_mean_abs_diff_ms = diffs / static_cast<double>(screen.size() - 1);
        s.screen_share_over_1_5x = static_cast<double>(long_ones) / static_cast<double>(screen.size());
    }
    if (s.frame.max > kLongFrameMs) {
        s.flags.push_back("long_frame");
    }

    if (data.frame_generation) {
        s.frames_generated = data.generated;
        s.fps_displayed = s.seconds > 0 ? (static_cast<double>(measured.size() + data.generated)) / s.seconds : 0;
    }

    std::vector<double> gpu;
    for (size_t i = first; i < data.gpu_ms.size() && i < data.frame_ms.size(); ++i) {
        if (data.gpu_ms[i] >= 0) {
            gpu.push_back(data.gpu_ms[i]);
        }
    }
    s.gpu = distribution(std::move(gpu));
    if (s.gpu.count == 0) {
        s.flags.push_back("no_gpu_time");
    }

    const Peak local = peak_mean(data.vram_local_mb);
    s.vram_local_peak_mb = local.peak;
    s.vram_local_mean_mb = local.mean;
    s.vram_nonlocal_peak_mb = peak_mean(data.vram_nonlocal_mb).peak;
    s.process_private_peak_mb = peak_mean(data.process_private_mb).peak;
    return s;
}

}  // namespace bench
