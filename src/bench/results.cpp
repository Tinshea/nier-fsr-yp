#include "bench/results.h"

#include <cmath>

namespace bench {
namespace {

bool valid_id(const std::string& id) {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return id != "." && id != "..";
}

bool bad(std::string& code, std::string& message, const std::string& text) {
    code = "E_CONFIG_KEY";
    message = text;
    return false;
}

void distribution(json::Writer& w, const char* key, const Distribution& d) {
    w.begin_object(key);
    w.number("mean", d.mean).number("median", d.median).number("stddev", d.stddev).number("p99", d.p99)
        .number("p999", d.p999).number("max", d.max).integer("count", d.count);
    w.end_object();
}

void optional_number(json::Writer& w, const char* key, double value) {
    if (value < 0) {
        w.null(key);
    } else {
        w.number(key, value, 1);
    }
}

void series(json::Writer& w, const char* key, const std::vector<double>& values) {
    w.begin_array(key, true);
    for (const double v : values) {
        if (v < 0) {
            w.null(nullptr);
        } else {
            w.number(nullptr, v, 3);
        }
    }
    w.end_array();
}

}  // namespace

bool parse_command(const std::string& text, Command& out, std::string& code, std::string& message) {
    out = Command{};
    json::Value root;
    std::string error;
    if (!json::parse(text, root, &error)) {
        return bad(code, message, "command.json is not valid JSON: " + error);
    }
    if (root.type != json::Value::Type::Object) {
        return bad(code, message, "command.json must be an object");
    }
    const json::Value* kind = root.find("command");
    if (!kind || kind->type != json::Value::Type::String) {
        return bad(code, message, "missing \"command\"");
    }
    if (kind->string == "abort") {
        out.kind = Command::Kind::Abort;
        for (const auto& [key, value] : root.object) {
            if (key != "command" && key != "run_id") {
                return bad(code, message, "unknown key \"" + key + "\" for abort");
            }
        }
        return true;
    }
    if (kind->string == "run") {
        out.kind = Command::Kind::Run;
        for (const auto& [key, value] : root.object) {
            if (key == "command") {
            } else if (key == "run_id" || key == "preset") {
                if (value.type != json::Value::Type::String) {
                    return bad(code, message, "\"" + key + "\" must be a string");
                }
                (key == "run_id" ? out.run_id : out.preset) = value.string;
            } else if (key == "record") {
                if (value.type != json::Value::Type::Bool) {
                    return bad(code, message, "\"record\" must be true or false");
                }
                out.record = value.boolean;
            } else {
                return bad(code, message, "unknown key \"" + key + "\" for run");
            }
        }
        if (!valid_id(out.run_id) || !valid_id(out.preset)) {
            return bad(code, message, "\"run_id\" and \"preset\" must be 1 to 64 characters among A-Z a-z 0-9 _ - .");
        }
        return true;
    }
    if (kind->string != "segment") {
        return bad(code, message, "unknown command \"" + kind->string + "\"");
    }
    for (const auto& [key, value] : root.object) {
        using T = json::Value::Type;
        const auto text_of = [&](std::string& target) {
            if (value.type != T::String) return bad(code, message, "\"" + key + "\" must be a string");
            target = value.string;
            return true;
        };
        const auto number_of = [&](double& target, double low, double high) {
            if (value.type != T::Number || !(value.number >= low && value.number <= high)) {
                return bad(code, message, "\"" + key + "\" must be a number from " + std::to_string(low) + " to " +
                                              std::to_string(high));
            }
            target = value.number;
            return true;
        };
        bool ok = true;
        if (key == "command") {
        } else if (key == "run_id") {
            ok = text_of(out.run_id);
        } else if (key == "scene") {
            ok = text_of(out.scene);
        } else if (key == "name") {
            ok = text_of(out.name);
        } else if (key == "variant") {
            ok = text_of(out.variant);
        } else if (key == "duration_s") {
            ok = number_of(out.duration_s, 1, 900);
        } else if (key == "warmup_s") {
            ok = number_of(out.warmup_s, 0, 120);
        } else if (key == "uncap_timeout_s") {
            ok = number_of(out.uncap_timeout_s, 0, 900);
        } else if (key == "wait_uncapped") {
            if (value.type != T::Bool) {
                return bad(code, message, "\"wait_uncapped\" must be true or false");
            }
            out.wait_uncapped = value.boolean;
        } else {
            return bad(code, message, "unknown key \"" + key + "\"");
        }
        if (!ok) {
            return false;
        }
    }
    if (!valid_id(out.run_id)) {
        return bad(code, message, "\"run_id\" must be 1 to 64 characters among A-Z a-z 0-9 _ - .");
    }
    if (!valid_id(out.scene) || !valid_id(out.name) || (!out.variant.empty() && !valid_id(out.variant))) {
        return bad(code, message, "\"scene\", \"name\" and \"variant\" use the characters A-Z a-z 0-9 _ - .");
    }
    return true;
}

void write_value(json::Writer& w, const char* key, const json::Value& value) {
    using T = json::Value::Type;
    switch (value.type) {
        case T::Null: w.null(key); break;
        case T::Bool: w.boolean(key, value.boolean); break;
        case T::Number: w.number(key, value.number, 6); break;
        case T::String: w.string(key, value.string); break;
        case T::Array:
            w.begin_array(key);
            for (const json::Value& item : value.array) write_value(w, nullptr, item);
            w.end_array();
            break;
        case T::Object:
            w.begin_object(key);
            for (const auto& [name, member] : value.object) write_value(w, name.c_str(), member);
            w.end_object();
            break;
    }
}

std::string to_json(const RunResult& run) {
    json::Writer w;
    w.begin_object();
    w.integer("schema_version", kSchemaVersion);
    w.string("run_id", run.run_id).string("mode", run.mode).string("preset", run.preset).string("started", run.started);

    w.begin_object("system");
    w.string("gpu", run.system.gpu).string("driver", run.system.driver).string("display", run.system.display)
        .string("game_bin_sha256", run.system.game_bin_sha256).string("nier_fsr_sha256", run.system.nier_fsr_sha256)
        .string("nams_version", run.system.nams_version).string("plugin_version", run.system.plugin_version)
        .string("os", run.system.os).string("cpu", run.system.cpu).integer("cpu_threads", run.system.cpu_threads);
    optional_number(w, "ram_gb", run.system.ram_gb);
    optional_number(w, "vram_total_mb", run.system.vram_total_mb);
    w.end_object();

    const Settings& s = run.settings;
    w.begin_object("settings");
    w.begin_object("nier_fsr");
    w.boolean("fsr", s.fsr).string("upscaler", s.upscaler).string("mode", s.mode)
        .integer("sharpness", s.sharpness_percent).boolean("frame_generation", s.frame_generation)
        .boolean("reactive_mask", s.reactive_mask).boolean("object_velocity", s.object_velocity)
        .boolean("fast_frame_generation", s.fast_frame_generation)
        .boolean("lean_meshes", s.lean_meshes)
        .boolean("smooth_loading", s.smooth_loading)
        .boolean("shadow_once", s.shadow_once)
        .boolean("empty_pads", s.empty_pads)
        .boolean("jump_control", s.jump_control)
        .boolean("even_steps", s.even_steps)
        .boolean("skip_repeats", s.skip_repeats)
        .boolean("press_memory", s.press_memory);
    w.end_object();
    w.begin_object("lodmod");
    optional_number(w, "render_scale", s.render_scale);
    w.end_object();
    write_value(w, "nier_fsr_file", s.nier_fsr_file);
    w.end_object();

    w.begin_array("scenes");
    for (const SceneResult& scene : run.scenes) {
        w.begin_object();
        w.string("id", scene.id);
        optional_number(w, "spawn_error_m", scene.spawn_error_m);
        optional_number(w, "load_s", scene.load_s);
        w.begin_array("segments");
        for (const SegmentResult& seg : scene.segments) {
            const SegmentStats& st = seg.stats;
            w.begin_object();
            w.string("name", seg.name).string("variant", seg.variant).number("seconds", st.seconds, 2)
                .number("warmup_seconds", st.warmup_seconds, 2).integer("frames_rendered", st.frames_rendered)
                .integer("frames_warmup", st.frames_warmup);
            if (s.frame_generation) {
                w.integer("frames_displayed", static_cast<long long>(st.frames_rendered + st.frames_generated));
            } else {
                w.integer("frames_displayed", st.frames_rendered);
            }
            w.begin_object("fps_rendered");
            w.number("mean", st.fps_mean, 2).number("p1_low", st.fps_p1_low, 2).number("p01_low", st.fps_p01_low, 2);
            w.end_object();
            w.begin_object("fps_displayed");
            if (s.frame_generation) {
                w.number("mean", st.fps_displayed, 2).string("source", seg.fps_displayed_source);
            } else {
                w.number("mean", st.fps_mean, 2).string("source", "rendered");
            }
            w.end_object();
            distribution(w, "frame_ms", st.frame);
            w.integer("stutters", st.stutters).number("stutters_per_min", st.stutters_per_min, 2);
            w.begin_object("stutter_causes");
            w.integer("pipelines", st.stutters_pipeline).integer("game", st.stutters_game)
                .integer("present", st.stutters_present).integer("unknown", st.stutters_unknown);
            w.end_object();
            w.begin_array("stutter_list");
            for (const SegmentStats::Stutter& one : st.stutter_list) {
                w.begin_object();
                w.number("at_s", one.at_s, 3).number("ms", one.ms, 2);
                optional_number(w, "game_ms", one.game_ms);
                optional_number(w, "present_ms", one.present_ms);
                w.number("pipeline_ms", one.pipeline_ms, 2).integer("pipelines", one.pipelines).string("cause", one.cause);
                w.end_object();
            }
            w.end_array();
            w.begin_object("frame_split");
            optional_number(w, "game_ms_mean", st.game_ms_mean);
            optional_number(w, "present_ms_mean", st.present_ms_mean);
            w.integer("pipelines_created", st.pipelines_created).number("pipeline_ms_total", st.pipeline_ms_total, 2);
            w.end_object();
            w.begin_object("pacing");
            w.number("mean_abs_diff_ms", st.pacing_mean_abs_diff_ms).number("share_over_1_5x", st.pacing_share_over_1_5x, 4);
            if (st.screen_count) {
                w.begin_object("screen");
                w.integer("frames", st.screen_count).number("mean_ms", st.screen_mean_ms, 3);
                w.number("p99_ms", st.screen_p99_ms, 3).number("mean_abs_diff_ms", st.screen_mean_abs_diff_ms, 3);
                w.number("share_over_1_5x", st.screen_share_over_1_5x, 4);
                w.end_object();
            }
            w.end_object();
            if (st.gpu.count) {
                distribution(w, "gpu_ms", st.gpu);
            } else {
                w.null("gpu_ms");
            }
            if (st.fsr_cost_ms < 0) {
                w.null("fsr_cost_ms");
            } else {
                w.number("fsr_cost_ms", st.fsr_cost_ms);
            }
            w.begin_object("vram_mb");
            optional_number(w, "peak", st.vram_local_peak_mb);
            optional_number(w, "mean", st.vram_local_mean_mb);
            optional_number(w, "nonlocal_peak", st.vram_nonlocal_peak_mb);
            w.end_object();
            optional_number(w, "process_private_peak_mb", st.process_private_peak_mb);
            w.begin_object("sensors");
            optional_number(w, "gpu_temp_c", seg.gpu_temp_c);
            optional_number(w, "gpu_core_mhz", seg.gpu_core_mhz);
            optional_number(w, "gpu_memory_mhz", seg.gpu_memory_mhz);
            optional_number(w, "gpu_power_percent", seg.gpu_power_percent);
            optional_number(w, "cpu_percent", seg.cpu_percent);
            w.end_object();
            // Share of the frame the GPU spends on it: near 1 the GPU is the limit.
            optional_number(w, "gpu_busy_share", st.gpu.count && st.frame.mean > 0 ? st.gpu.mean / st.frame.mean : -1);
            w.begin_array("cpu_threads");
            for (const ThreadCpu& t : seg.threads) {
                w.begin_object();
                w.integer("id", t.id).string("name", t.name).number("cpu_percent", t.cpu_percent, 1);
                w.end_object();
            }
            w.end_array();
            w.string("uncap", seg.uncap).number("waited_uncap_s", seg.waited_uncap_s, 1);
            w.begin_array("flags", true);
            for (const std::string& f : st.flags) w.string(nullptr, f);
            w.end_array();
            series(w, "frame_times_ms", seg.frame_ms);
            series(w, "gpu_times_ms", seg.gpu_ms);
            series(w, "game_times_ms", seg.game_ms);
            series(w, "present_times_ms", seg.present_ms);
            series(w, "pipeline_times_ms", seg.pipeline_ms);
            series(w, "pipelines_per_frame", std::vector<double>(seg.pipelines.begin(), seg.pipelines.end()));
            w.begin_object("sensor_series");
            series(w, "gpu_temp_c", seg.sensor_series.gpu_temp_c);
            series(w, "gpu_core_mhz", seg.sensor_series.gpu_core_mhz);
            series(w, "gpu_memory_mhz", seg.sensor_series.gpu_memory_mhz);
            series(w, "gpu_power_percent", seg.sensor_series.gpu_power_percent);
            series(w, "cpu_percent", seg.sensor_series.cpu_percent);
            series(w, "vram_mb", seg.sensor_series.vram_mb);
            series(w, "io_read_mb", seg.sensor_series.io_read_mb);
            w.end_object();
            w.end_object();
        }
        w.end_array();
        w.end_object();
    }
    w.end_array();

    // In-game safety cycle (§ 6.3) starts in B2; a single development segment changes nothing.
    w.null("safety");
    if (run.aborted_code.empty()) {
        w.null("aborted");
    } else {
        w.begin_object("aborted");
        w.string("code", run.aborted_code).string("message", run.aborted_message);
        w.end_object();
    }
    w.end_object();
    return w.text();
}

}  // namespace bench
