#include "bench/report.h"

#include <algorithm>

#include "bench/json.h"

namespace bench::report {
namespace {

using json::Value;

const Value* member(const Value* v, const char* key) { return v ? v->find(key) : nullptr; }

std::string text(const Value* v, const char* key) {
    const Value* m = member(v, key);
    return m && m->type == Value::Type::String ? m->string : std::string();
}

double number(const Value* v, const char* key, double fallback = 0) {
    const Value* m = member(v, key);
    return m && m->type == Value::Type::Number ? m->number : fallback;
}

bool boolean(const Value* v, const char* key) {
    const Value* m = member(v, key);
    return m && m->type == Value::Type::Bool && m->boolean;
}

Segment segment(const Value& s, const std::string& scene) {
    Segment out;
    out.scene = scene;
    out.name = text(&s, "name");
    out.seconds = number(&s, "seconds");
    const Value* fps = s.find("fps_rendered");
    out.fps_mean = number(fps, "mean");
    out.fps_p1_low = number(fps, "p1_low");
    out.fps_p01_low = number(fps, "p01_low");
    out.fps_displayed = number(s.find("fps_displayed"), "mean", out.fps_mean);
    out.stutters = static_cast<int>(number(&s, "stutters"));
    out.stutters_per_min = number(&s, "stutters_per_min");
    const Value* frame = s.find("frame_ms");
    out.frame_mean = number(frame, "mean");
    out.frame_median = number(frame, "median");
    out.frame_p99 = number(frame, "p99");
    out.frame_p999 = number(frame, "p999");
    out.frame_max = number(frame, "max");
    out.frame_stddev = number(frame, "stddev");
    out.gpu_mean = number(s.find("gpu_ms"), "mean", -1);
    out.fsr_cost = number(&s, "fsr_cost_ms", -1);
    const Value* vram = s.find("vram_mb");
    out.vram_peak = number(vram, "peak", -1);
    out.vram_mean = number(vram, "mean", -1);
    out.private_peak = number(&s, "process_private_peak_mb", -1);
    out.gpu_busy_share = number(&s, "gpu_busy_share", -1);
    const Value* sensors = s.find("sensors");
    out.gpu_temp = number(sensors, "gpu_temp_c", -1);
    out.gpu_mhz = number(sensors, "gpu_core_mhz", -1);
    out.gpu_power = number(sensors, "gpu_power_percent", -1);
    out.cpu_percent = number(sensors, "cpu_percent", -1);
    if (const Value* series = s.find("frame_times_ms"); series && series->type == Value::Type::Array) {
        const size_t warmup = static_cast<size_t>(std::max(0.0, number(&s, "frames_warmup")));
        for (size_t i = std::min(warmup, series->array.size()); i < series->array.size(); ++i) {
            out.frame_ms.push_back(static_cast<float>(series->array[i].number));
        }
    }
    const auto numbers = [](const Value* from, const char* key, size_t skip, std::vector<float>& into) {
        const Value* list = from ? from->find(key) : nullptr;
        if (!list || list->type != Value::Type::Array) return;
        for (size_t i = std::min(skip, list->array.size()); i < list->array.size(); ++i) {
            into.push_back(list->array[i].type == Value::Type::Number ? static_cast<float>(list->array[i].number) : -1.0f);
        }
    };
    out.warmup_frames = static_cast<int>(std::max(0.0, number(&s, "frames_warmup")));
    out.frames = static_cast<int>(number(&s, "frames_rendered"));
    numbers(&s, "gpu_times_ms", static_cast<size_t>(out.warmup_frames), out.gpu_ms);
    const Value* per_second = s.find("sensor_series");
    numbers(per_second, "gpu_temp_c", 0, out.temp_s);
    numbers(per_second, "gpu_core_mhz", 0, out.mhz_s);
    numbers(per_second, "gpu_power_percent", 0, out.power_s);
    numbers(per_second, "cpu_percent", 0, out.cpu_s);
    numbers(per_second, "vram_mb", 0, out.vram_s);
    numbers(per_second, "io_read_mb", 0, out.io_s);
    numbers(&s, "game_times_ms", static_cast<size_t>(out.warmup_frames), out.game_ms);
    numbers(&s, "present_times_ms", static_cast<size_t>(out.warmup_frames), out.present_ms);
    numbers(&s, "pipeline_times_ms", static_cast<size_t>(out.warmup_frames), out.pipeline_ms);
    if (const Value* causes = s.find("stutter_causes"); causes && causes->type == Value::Type::Object) {
        out.stutters_pipeline = static_cast<int>(number(causes, "pipelines"));
        out.stutters_game = static_cast<int>(number(causes, "game"));
        out.stutters_present = static_cast<int>(number(causes, "present"));
        out.stutters_unknown = static_cast<int>(number(causes, "unknown"));
    }
    if (const Value* split = s.find("frame_split"); split && split->type == Value::Type::Object) {
        out.pipelines_created = static_cast<int>(number(split, "pipelines_created", -1));
        out.pipeline_ms_total = number(split, "pipeline_ms_total", -1);
        out.game_ms_mean = number(split, "game_ms_mean", -1);
        out.present_ms_mean = number(split, "present_ms_mean", -1);
    }
    if (const Value* list = s.find("stutter_list"); list && list->type == Value::Type::Array) {
        for (const Value& v : list->array) {
            Segment::Stutter st;
            st.at_s = number(&v, "at_s");
            st.ms = number(&v, "ms");
            st.game_ms = number(&v, "game_ms", -1);
            st.present_ms = number(&v, "present_ms", -1);
            st.pipeline_ms = number(&v, "pipeline_ms");
            st.pipelines = static_cast<int>(number(&v, "pipelines"));
            st.cause = text(&v, "cause");
            out.stutter_list.push_back(std::move(st));
        }
    }
    const Value* pacing = s.find("pacing");
    out.pacing_diff_ms = number(pacing, "mean_abs_diff_ms", -1);
    out.share_over_1_5x = number(pacing, "share_over_1_5x", -1);
    out.gpu_p99 = number(s.find("gpu_ms"), "p99", -1);
    out.gpu_max = number(s.find("gpu_ms"), "max", -1);
    out.vram_nonlocal_peak = number(vram, "nonlocal_peak", -1);
    out.gpu_memory_mhz = number(sensors, "gpu_memory_mhz", -1);
    out.uncap = text(&s, "uncap");
    out.waited_uncap_s = number(&s, "waited_uncap_s");
    if (const Value* flags = s.find("flags"); flags && flags->type == Value::Type::Array) {
        for (const Value& f : flags->array) out.flags.push_back(f.string);
    }
    if (const Value* threads = s.find("cpu_threads"); threads && threads->type == Value::Type::Array) {
        for (const Value& t : threads->array) out.threads.push_back({text(&t, "name"), number(&t, "cpu_percent")});
    }
    return out;
}

}  // namespace

bool parse_run(const std::string& input, Run& out, std::string& error) {
    Value root;
    if (!json::parse(input, root, &error)) {
        return false;
    }
    const Value* scenes = root.find("scenes");
    if (!scenes || scenes->type != Value::Type::Array || number(&root, "schema_version") != 1) {
        error = "not a results file";
        return false;
    }
    out = Run{};
    out.run_id = text(&root, "run_id");
    out.preset = text(&root, "preset");
    out.started = text(&root, "started");
    const Value* system = root.find("system");
    out.gpu = text(system, "gpu");
    out.driver = text(system, "driver");
    out.display = text(system, "display");
    out.os = text(system, "os");
    out.cpu = text(system, "cpu");
    out.cpu_threads = static_cast<int>(number(system, "cpu_threads"));
    out.ram_gb = number(system, "ram_gb", -1);
    out.vram_total_mb = number(system, "vram_total_mb", -1);
    out.nams_version = text(system, "nams_version");
    out.plugin_version = text(system, "plugin_version");
    out.game_bin_sha256 = text(system, "game_bin_sha256");
    out.nier_fsr_sha256 = text(system, "nier_fsr_sha256");
    out.render_scale = number(member(root.find("settings"), "lodmod"), "render_scale", -1);
    const Value* fsr = member(root.find("settings"), "nier_fsr");
    out.fsr = boolean(fsr, "fsr");
    out.upscaler = text(fsr, "upscaler");
    out.mode = text(fsr, "mode");
    out.sharpness = static_cast<int>(number(fsr, "sharpness"));
    out.frame_generation = boolean(fsr, "frame_generation");
    out.fast_frame_generation = boolean(fsr, "fast_frame_generation");  // absent from older files: false
    out.lean_meshes = boolean(fsr, "lean_meshes");                      // likewise
    out.smooth_loading = boolean(fsr, "smooth_loading");                // likewise
    out.shadow_once = boolean(fsr, "shadow_once");                      // likewise
    out.empty_pads = boolean(fsr, "empty_pads");                        // likewise
    out.jump_control = boolean(fsr, "jump_control");                    // likewise
    out.even_steps = boolean(fsr, "even_steps");                        // likewise
    out.skip_repeats = boolean(fsr, "skip_repeats");                    // likewise
    out.press_memory = boolean(fsr, "press_memory");                    // likewise
    out.reactive_mask = boolean(fsr, "reactive_mask");
    out.object_velocity = boolean(fsr, "object_velocity");
    for (const Value& scene : scenes->array) {
        const std::string id = text(&scene, "id");
        const double load_s = number(&scene, "load_s", -1);
        if (const Value* segments = scene.find("segments"); segments && segments->type == Value::Type::Array) {
            for (const Value& s : segments->array) {
                out.segments.push_back(segment(s, id));
                out.segments.back().load_s = load_s;
            }
        }
    }
    const Value* aborted = root.find("aborted");
    out.aborted_code = text(aborted, "code");
    out.aborted_message = text(aborted, "message");
    return true;
}

std::vector<History> parse_history(const std::string& input) {
    std::vector<History> out;
    Value root;
    if (!json::parse(input, root) || root.type != Value::Type::Array) {
        return out;
    }
    for (auto it = root.array.rbegin(); it != root.array.rend(); ++it) {
        if (it->type != Value::Type::Object) continue;
        History h;
        h.run_id = text(&*it, "run_id");
        h.started = text(&*it, "started");
        h.preset = text(&*it, "preset");
        h.scene = text(&*it, "scene");
        h.segment = text(&*it, "segment");
        h.result = text(&*it, "result");
        h.upscaler = text(&*it, "upscaler");
        h.mode = text(&*it, "mode");
        h.fps_mean = number(&*it, "fps_mean");
        h.fps_p1_low = number(&*it, "fps_p1_low");
        h.frame_generation = boolean(&*it, "frame_generation");
        out.push_back(std::move(h));
    }
    return out;
}

}  // namespace bench::report
