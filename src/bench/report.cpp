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
    if (const Value* series = s.find("frame_times_ms"); series && series->type == Value::Type::Array) {
        const size_t warmup = static_cast<size_t>(std::max(0.0, number(&s, "frames_warmup")));
        for (size_t i = std::min(warmup, series->array.size()); i < series->array.size(); ++i) {
            out.frame_ms.push_back(static_cast<float>(series->array[i].number));
        }
    }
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
    const Value* fsr = member(root.find("settings"), "nier_fsr");
    out.fsr = boolean(fsr, "fsr");
    out.upscaler = text(fsr, "upscaler");
    out.mode = text(fsr, "mode");
    out.sharpness = static_cast<int>(number(fsr, "sharpness"));
    out.frame_generation = boolean(fsr, "frame_generation");
    out.reactive_mask = boolean(fsr, "reactive_mask");
    out.object_velocity = boolean(fsr, "object_velocity");
    for (const Value& scene : scenes->array) {
        const std::string id = text(&scene, "id");
        if (const Value* segments = scene.find("segments"); segments && segments->type == Value::Type::Array) {
            for (const Value& s : segments->array) out.segments.push_back(segment(s, id));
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
