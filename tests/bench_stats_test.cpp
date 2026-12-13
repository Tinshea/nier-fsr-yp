// Benchmark (B1): statistics on known frame times, agreement with diag::bench, JSON round trip, command file.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "bench/json.h"
#include "bench/results.h"
#include "bench/stats.h"
#include "diag/bench.h"

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);      \
            return 1;                                                       \
        }                                                                   \
    } while (false)

namespace {

bool near(double a, double b, double tolerance = 1e-9) { return std::fabs(a - b) <= tolerance; }

int test_stats() {
    // Warm-up: 10 s of 100 ms frames (shader compilation there must not be flagged), then the measured part.
    bench::SegmentData data;
    data.warmup_s = 10;
    data.frame_ms.assign(100, 100.0);
    for (int i = 0; i < 990; ++i) data.frame_ms.push_back(10.0);
    for (int i = 0; i < 10; ++i) data.frame_ms.push_back(40.0);
    data.gpu_ms.assign(data.frame_ms.size(), -1.0);
    for (size_t i = 100; i < data.frame_ms.size(); i += 2) data.gpu_ms[i] = 8.0;
    auto s = bench::compute(data);
    CHECK(s.frames_total == 1100 && s.frames_warmup == 100 && s.frames_rendered == 1000);
    CHECK(near(s.warmup_seconds, 10.0));
    CHECK(near(s.seconds, 10.3, 1e-9));
    CHECK(near(s.fps_mean, 1000.0 / 10.3, 1e-9));
    CHECK(near(s.fps_p1_low, 25.0) && near(s.fps_p01_low, 25.0));
    CHECK(near(s.frame.median, 10.0) && near(s.frame.max, 40.0));
    CHECK(s.stutters == 10 && near(s.stutters_per_min, 10 * 60.0 / 10.3, 1e-9));
    CHECK(s.flags.empty());
    CHECK(s.gpu.count == 500 && near(s.gpu.mean, 8.0));

    // Same numbers as the existing segment statistics (diag/bench.cpp) on the measured part.
    const std::vector<double> measured(data.frame_ms.begin() + 100, data.frame_ms.end());
    const auto old = diag::bench::summarize(measured);
    CHECK(old.frames == s.frames_rendered && near(old.average_fps, s.fps_mean, 1e-9));
    CHECK(near(old.low1_fps, s.fps_p1_low) && near(old.low01_fps, s.fps_p01_low) && old.hitches == s.stutters);

    // Pacing: alternating 10 / 20 ms.
    bench::SegmentData alt;
    alt.warmup_s = 0;
    for (int i = 0; i < 100; ++i) alt.frame_ms.push_back(i % 2 ? 20.0 : 10.0);
    s = bench::compute(alt);
    CHECK(near(s.pacing_mean_abs_diff_ms, 10.0));
    CHECK(near(s.pacing_share_over_1_5x, 0.0));  // 20 < 1.5 x 15
    CHECK(s.stutters == 0);
    CHECK(s.flags.size() == 1 && s.flags[0] == "no_gpu_time");

    // A very long frame in the measured part; too short.
    bench::SegmentData spike;
    spike.warmup_s = 0;
    spike.frame_ms = {10, 10, 150, 10};
    s = bench::compute(spike);
    CHECK(s.flags.front() == "long_frame");
    bench::SegmentData empty;
    CHECK(bench::compute(empty).flags.front() == "too_short");

    // Frame generation: displayed = rendered + generated; VRAM peak and mean.
    bench::SegmentData fg;
    fg.warmup_s = 0;
    fg.frame_ms.assign(500, 10.0);
    fg.frame_generation = true;
    fg.generated = 500;
    fg.vram_local_mb = {7000, 7400, 7200};
    s = bench::compute(fg);
    CHECK(near(s.fps_displayed, 200.0, 1e-9) && near(s.fps_mean, 100.0, 1e-9));
    CHECK(near(s.vram_local_peak_mb, 7400) && near(s.vram_local_mean_mb, 7200));
    CHECK(s.vram_nonlocal_peak_mb < 0);

    // Causes of stutters: pipelines created, the game's work, the wait inside Present; old files: unknown.
    bench::SegmentData causes;
    causes.warmup_s = 0;
    causes.frame_ms.assign(100, 10.0);
    causes.game_ms.assign(100, 6.0);
    causes.present_ms.assign(100, 4.0);
    causes.pipeline_ms.assign(100, 0.0);
    causes.pipelines.assign(100, 0);
    causes.frame_ms[10] = 60, causes.game_ms[10] = 56, causes.pipeline_ms[10] = 40, causes.pipelines[10] = 3;
    causes.frame_ms[20] = 50, causes.game_ms[20] = 46;
    causes.frame_ms[30] = 40, causes.present_ms[30] = 34;
    s = bench::compute(causes);
    CHECK(s.stutters == 3);
    CHECK(s.stutters_pipeline == 1 && s.stutters_game == 1 && s.stutters_present == 1 && s.stutters_unknown == 0);
    CHECK(s.pipelines_created == 3 && near(s.pipeline_ms_total, 40));
    CHECK(s.stutter_list.size() == 3 && near(s.stutter_list[0].at_s, 0.1) && s.stutter_list[1].cause == std::string("game"));
    causes.game_ms.clear();
    s = bench::compute(causes);
    CHECK(s.stutters_unknown == 3);

    // 60 FPS cap: held, released, one long frame inside, too few frames.
    std::vector<double> capped(200, 1000.0 / 60.0);
    CHECK(bench::looks_capped(capped));
    capped[190] = 25;
    CHECK(bench::looks_capped(capped));
    capped.insert(capped.end(), 30, 12.0);
    CHECK(!bench::looks_capped(capped));
    CHECK(!bench::looks_capped(std::vector<double>(10, 1000.0 / 60.0)));
    CHECK(!bench::looks_capped(std::vector<double>(200, 10.0)));

    // Distribution: sample standard deviation.
    const auto d = bench::distribution({2, 4, 4, 4, 5, 5, 7, 9});
    CHECK(near(d.mean, 5.0) && near(d.stddev, std::sqrt(32.0 / 7.0), 1e-12) && near(d.median, 5.0));
    return 0;
}

int test_json() {
    bench::json::Value v;
    std::string error;
    CHECK(bench::json::parse(" {\"a\": [1, -2.5e1, true, null], \"b\": \"x\\\"\\u00e9\\n\", \"c\": {}} ", v, &error));
    CHECK(v.type == bench::json::Value::Type::Object && v.object.size() == 3);
    CHECK(v.find("a")->array.size() == 4 && near(v.find("a")->array[1].number, -25.0));
    CHECK(v.find("b")->string == "x\"\xC3\xA9\n");
    CHECK(!bench::json::parse("{\"a\": 1,}", v, &error));
    CHECK(!bench::json::parse("{\"a\": 1} x", v, &error));
    CHECK(!bench::json::parse("[1, 2", v, &error));
    CHECK(!bench::json::parse("", v, &error));

    bench::json::Writer w;
    w.begin_object().string("s", "a\"b\\c\x01").number("n", 12.5).number("z", 3.0).number("nan", NAN)
        .begin_array("list", true).integer(nullptr, 1).integer(nullptr, 2).end_array()
        .begin_object("empty").end_object().end_object();
    CHECK(bench::json::parse(w.text(), v, &error));
    CHECK(v.find("s")->string == "a\"b\\c\x01");
    CHECK(v.find("n")->number == 12.5 && v.find("z")->number == 3.0);
    CHECK(v.find("nan")->type == bench::json::Value::Type::Null);
    CHECK(w.text().find("[1, 2]") != std::string::npos);
    return 0;
}

int test_command() {
    bench::Command c;
    std::string code, message;
    CHECK(bench::parse_command(R"({"command": "segment", "run_id": "b1_test-1", "name": "fireworks_static",
        "scene": "park_fireworks", "duration_s": 30, "warmup_s": 10, "wait_uncapped": false})", c, code, message));
    CHECK(c.kind == bench::Command::Kind::Segment && c.run_id == "b1_test-1" && c.name == "fireworks_static");
    CHECK(c.duration_s == 30 && c.warmup_s == 10 && !c.wait_uncapped && c.uncap_timeout_s == 240);
    CHECK(bench::parse_command(R"({"command": "abort"})", c, code, message) && c.kind == bench::Command::Kind::Abort);
    // Unknown key, bad values, unsafe names: E_CONFIG_KEY.
    CHECK(!bench::parse_command(R"({"command": "segment", "run_id": "x", "duraton_s": 5})", c, code, message));
    CHECK(code == "E_CONFIG_KEY" && message.find("duraton_s") != std::string::npos);
    CHECK(!bench::parse_command(R"({"command": "segment", "run_id": "x", "duration_s": 0})", c, code, message));
    CHECK(!bench::parse_command(R"({"command": "segment", "run_id": "..\\evil"})", c, code, message));
    CHECK(!bench::parse_command(R"({"command": "segment"})", c, code, message));
    CHECK(!bench::parse_command(R"({"command": "segment", "run_id": "x", "name": "a/b"})", c, code, message));
    CHECK(!bench::parse_command(R"({"command": "reboot"})", c, code, message));
    CHECK(!bench::parse_command("not json", c, code, message));
    return 0;
}

int test_results(const char* sample_path) {
    bench::RunResult run;
    run.run_id = "2026-12-08T14-03-12_dev";
    run.started = "2026-12-08T14:03:12";
    run.system = {"AMD Radeon RX 7700 XT", "32.0.21025.1", "2560x1440@240", "aa", "bb", "1.0.0", "0.1.0", "10.0.26300"};
    run.settings.fsr = true;
    run.settings.upscaler = "4";
    run.settings.mode = "quality";
    run.settings.sharpness_percent = 50;
    run.settings.frame_generation = true;
    run.settings.render_scale = 1.0;
    std::string error;
    CHECK(bench::json::parse(R"({"fsr": true, "upscaler": "4", "reactive_mask": "off"})", run.settings.nier_fsr_file, &error));
    bench::SegmentData data;
    data.warmup_s = 1;
    data.frame_ms.assign(400, 10.0);
    data.gpu_ms.assign(400, 9.0);
    data.frame_generation = true;
    data.generated = 300;
    data.fsr_cost_ms = 2.6;
    data.vram_local_mb = {7300, 7420};
    bench::SegmentResult seg;
    seg.name = "fireworks_static";
    seg.stats = bench::compute(data);
    seg.frame_ms = data.frame_ms;
    seg.gpu_ms = data.gpu_ms;
    seg.gpu_ms[5] = -1;
    seg.uncap = "detected";
    seg.waited_uncap_s = 95.5;
    seg.threads = {{1234, "render", 87.5}};
    run.scenes.push_back({"park_fireworks", -1, {seg}});

    const std::string text = bench::to_json(run);
    bench::json::Value v;
    CHECK(bench::json::parse(text, v, &error));
    CHECK(v.find("schema_version")->number == 1);
    const auto& s0 = v.find("scenes")->array[0].find("segments")->array[0];
    CHECK(s0.find("frames_rendered")->number == 300);
    CHECK(s0.find("frames_displayed")->number == 600);
    CHECK(near(s0.find("fps_rendered")->find("mean")->number, 100.0));
    CHECK(near(s0.find("fps_displayed")->find("mean")->number, 200.0));
    CHECK(s0.find("fsr_cost_ms")->number == 2.6);
    CHECK(s0.find("gpu_times_ms")->array[5].type == bench::json::Value::Type::Null);
    CHECK(v.find("settings")->find("nier_fsr_file")->find("reactive_mask")->string == "off");
    CHECK(v.find("aborted")->type == bench::json::Value::Type::Null);

    if (sample_path) {
        FILE* f = nullptr;
        CHECK(fopen_s(&f, sample_path, "wb") == 0 && f);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
    return 0;
}

// Frame times recorded in game (B1 trial), rounded to 0.001 ms in the results file: the statistics computed again
// must give the values the plugin wrote, within that rounding.
int test_recorded(const char* path) {
    FILE* f = nullptr;
    CHECK(fopen_s(&f, path, "rb") == 0 && f);
    bench::SegmentData data;
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        if (line[0] != '#' && line[0] != '\n') data.frame_ms.push_back(std::atof(line));
    }
    std::fclose(f);
    data.warmup_s = 10;
    const auto s = bench::compute(data);
    std::printf("recorded: %u frames, %.2f FPS, 1%% low %.2f, 0.1%% low %.2f, %u stutters\n", s.frames_rendered,
                s.fps_mean, s.fps_p1_low, s.fps_p01_low, s.stutters);
    CHECK(data.frame_ms.size() == 4338);
    CHECK(s.frames_rendered >= 3253 && s.frames_rendered <= 3255);
    CHECK(near(s.fps_mean, 108.46, 0.02));
    CHECK(near(s.fps_p1_low, 93.17, 0.02) && near(s.fps_p01_low, 76.61, 0.02));
    CHECK(s.stutters == 2 && s.flags.size() == 1 && s.flags[0] == "no_gpu_time");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (int failed = test_stats()) return failed;
    if (int failed = test_json()) return failed;
    if (int failed = test_command()) return failed;
    if (int failed = test_results(argc > 1 ? argv[1] : nullptr)) return failed;
    if (argc > 2) {
        if (int failed = test_recorded(argv[2])) return failed;
    }
    std::printf("bench stats, json, command and results: ok\n");
    return 0;
}
