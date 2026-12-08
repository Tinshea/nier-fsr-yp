#include "bench/stats.h"

#include <algorithm>
#include <cmath>

namespace bench {
namespace {

constexpr double kShaderCompilationMs = 100.0;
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
    s.pacing_mean_abs_diff_ms = diff_sum / static_cast<double>(measured.size() - 1);
    s.pacing_share_over_1_5x = static_cast<double>(over) / static_cast<double>(measured.size());
    if (s.frame.max > kShaderCompilationMs) {
        s.flags.push_back("shader_compilation_suspected");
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
