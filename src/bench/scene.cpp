#include "bench/scene.h"

#include <cstdlib>
#include <sstream>

#include "bench/json.h"
#include "bench/toml.h"

namespace bench {
namespace {

using json::Value;

struct Key {
    const char* name;
    unsigned scan;
};

// Same table as tools/gamectl.py (scan codes of a QWERTY layout: the game reads positions, so `w` is the key above
// `s` on any layout).
constexpr Key kKeys[] = {
    {"w", 0x11}, {"a", 0x1E}, {"s", 0x1F}, {"d", 0x20}, {"e", 0x12}, {"q", 0x10}, {"f", 0x21}, {"enter", 0x1C},
    {"esc", 0x01}, {"space", 0x39}, {"tab", 0x0F}, {"backspace", 0x0E}, {"up", 0x148}, {"down", 0x150},
    {"left", 0x14B}, {"right", 0x14D}, {"alt", 0x38}, {"home", 0x147}, {"shift", 0x2A}, {"ctrl", 0x1D},
    {"r", 0x13}, {"c", 0x2E}, {"v", 0x2F}, {"g", 0x22},
    {"lmb", 0x201}, {"rmb", 0x202}, {"mmb", 0x203},  // mouse buttons: 0x200 + button (driver.cpp)
};

bool as_number(const Value* v, double& out) {
    if (!v || v->type != Value::Type::Number) {
        return false;
    }
    out = v->number;
    return true;
}

bool as_string(const Value* v, std::string& out) {
    if (!v || v->type != Value::Type::String) {
        return false;
    }
    out = v->string;
    return true;
}

bool as_vec3(const Value* v, float out[3]) {
    if (!v || v->type != Value::Type::Array || v->array.size() != 3) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (v->array[i].type != Value::Type::Number) {
            return false;
        }
        out[i] = static_cast<float>(v->array[i].number);
    }
    return true;
}

// Every key of `object` must be in `known`.
bool only_known(const Value& object, std::initializer_list<const char*> known, const std::string& where,
                std::string& error) {
    for (const auto& [key, value] : object.object) {
        bool ok = false;
        for (const char* k : known) {
            ok = ok || key == k;
        }
        if (!ok) {
            error = where + ": unknown key \"" + key + "\"";
            return false;
        }
    }
    return true;
}

bool parse_step(const Value& v, size_t index, Step& out, std::string& error) {
    const std::string where = "step " + std::to_string(index + 1);
    std::string kind;
    if (!as_string(v.find("kind"), kind)) {
        error = where + ": missing kind";
        return false;
    }
    if (kind == "wait") {
        out.kind = Step::Kind::Wait;
        if (!only_known(v, {"kind", "seconds"}, where, error)) return false;
        if (!as_number(v.find("seconds"), out.seconds) || out.seconds < 0 || out.seconds > 600) {
            error = where + ": seconds must be 0 to 600";
            return false;
        }
        return true;
    }
    if (kind == "input") {
        out.kind = Step::Kind::Input;
        if (!only_known(v, {"kind", "actions"}, where, error)) return false;
        std::string text;
        if (!as_string(v.find("actions"), text)) {
            error = where + ": missing actions";
            return false;
        }
        std::string why;
        if (!parse_actions(text, out.actions, why)) {
            error = where + ": " + why;
            return false;
        }
        return true;
    }
    if (kind == "segment") {
        out.kind = Step::Kind::Segment;
        if (!only_known(v, {"kind", "name", "duration_s", "warmup_s", "camera", "input_fallback", "iq_capture"}, where,
                        error)) {
            return false;
        }
        if (!as_string(v.find("name"), out.name) || !valid_id(out.name)) {
            error = where + ": name must be [A-Za-z0-9_.-], 1 to 64 characters";
            return false;
        }
        if (!as_number(v.find("duration_s"), out.duration_s) || out.duration_s < 1 || out.duration_s > 900) {
            error = where + ": duration_s must be 1 to 900";
            return false;
        }
        if (v.find("warmup_s") && (!as_number(v.find("warmup_s"), out.warmup_s) || out.warmup_s < 0 ||
                                   out.warmup_s > 120)) {
            error = where + ": warmup_s must be 0 to 120";
            return false;
        }
        std::string camera = "hold";
        if (v.find("camera") && !as_string(v.find("camera"), camera)) {
            error = where + ": camera must be a string";
            return false;
        }
        std::string fallback;
        const bool has_fallback = as_string(v.find("input_fallback"), fallback);
        if (camera == "hold" || camera == "game") {
            out.camera = "hold";
        } else if (camera == "input" || camera.rfind("path:", 0) == 0) {
            // Imposed paths come in B4: until then a path runs its input fallback.
            if (!has_fallback) {
                error = where + ": camera \"" + camera + "\" needs input_fallback";
                return false;
            }
            out.camera = "input";
        } else if (camera == "flight") {
            out.camera = "flight";
        } else if (camera == "walk") {
            out.camera = "walk";
        } else if (camera.rfind("fight:", 0) == 0 && valid_id(camera.substr(6))) {
            out.camera = "fight";
            out.fight = camera.substr(6);
        } else {
            error = where + ": camera must be hold, game, input, walk, flight, path:<file> or fight:<name>";
            return false;
        }
        if (has_fallback) {
            std::string why;
            if (!parse_actions(fallback, out.actions, why)) {
                error = where + ": input_fallback: " + why;
                return false;
            }
        }
        return true;
    }
    if (kind == "walk_to") {
        out.kind = Step::Kind::WalkTo;
        if (!only_known(v, {"kind", "target", "final_forward", "tolerance_m", "timeout_s"}, where, error)) return false;
        if (!as_vec3(v.find("target"), out.target)) {
            error = where + ": target must be [x, y, z]";
            return false;
        }
        if (v.find("final_forward")) {
            if (!as_vec3(v.find("final_forward"), out.final_forward)) {
                error = where + ": final_forward must be [x, y, z]";
                return false;
            }
            out.has_final_forward = true;
        }
        if (v.find("tolerance_m") && (!as_number(v.find("tolerance_m"), out.tolerance_m) || out.tolerance_m < 0.3 ||
                                      out.tolerance_m > 20)) {
            error = where + ": tolerance_m must be 0.3 to 20";
            return false;
        }
        if (v.find("timeout_s") && (!as_number(v.find("timeout_s"), out.timeout_s) || out.timeout_s < 5 ||
                                    out.timeout_s > 600)) {
            error = where + ": timeout_s must be 5 to 600";
            return false;
        }
        return true;
    }
    error = where + ": unknown kind \"" + kind + "\"";
    return false;
}

}  // namespace

bool valid_id(const std::string& id) {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.')) {
            return false;
        }
    }
    return id != "." && id != "..";
}

unsigned scan_code(const std::string& key) {
    for (const Key& k : kKeys) {
        if (key == k.name) {
            return k.scan;
        }
    }
    return 0;
}

bool parse_actions(const std::string& text, std::vector<Action>& out, std::string& error) {
    out.clear();
    std::stringstream all(text);
    std::string part;
    while (std::getline(all, part, ';')) {
        std::stringstream words(part);
        std::string verb;
        if (!(words >> verb)) {
            continue;
        }
        Action a;
        if (verb == "tap" || verb == "hold" || verb == "release") {
            a.kind = verb == "tap" ? Action::Kind::Tap : verb == "hold" ? Action::Kind::Hold : Action::Kind::Release;
            if (!(words >> a.key) || !scan_code(a.key)) {
                error = "unknown key in \"" + part + "\"";
                return false;
            }
        } else if (verb == "mouse") {
            a.kind = Action::Kind::Mouse;
            if (!(words >> a.dx >> a.dy >> a.ms) || a.ms < 0 || a.ms > 600000) {
                error = "expected mouse <dx> <dy> <ms> in \"" + part + "\"";
                return false;
            }
        } else if (verb == "sleep") {
            a.kind = Action::Kind::Sleep;
            if (!(words >> a.ms) || a.ms < 0 || a.ms > 600000) {
                error = "expected sleep <ms> in \"" + part + "\"";
                return false;
            }
        } else {
            error = "unknown action \"" + verb + "\"";
            return false;
        }
        std::string extra;
        if (words >> extra) {
            error = "too many words in \"" + part + "\"";
            return false;
        }
        out.push_back(a);
    }
    if (out.empty()) {
        error = "no action";
        return false;
    }
    return true;
}

int duration_ms(const std::vector<Action>& actions) {
    int total = 0;
    int origin = 0;
    for (const Action& a : actions) {
        if (a.kind == Action::Kind::At) {
            if (a.ms == 0) {
                origin = total;
            } else if (origin + a.ms > total) {
                total = origin + a.ms;
            }
            continue;
        }
        total += a.kind == Action::Kind::Tap ? 80 : (a.kind == Action::Kind::Mouse || a.kind == Action::Kind::Sleep)
                                                         ? a.ms
                                                         : 0;
    }
    return total;
}

bool valid_place(const std::string& place) {
    const size_t space = place.find(' ');
    if (space == std::string::npos || space == 0 || space > 4 || !valid_id(place.substr(space + 1)) ||
        place.size() - space - 1 > 39) {
        return false;
    }
    return place.find_first_not_of("0123456789abcdefABCDEF") == space;
}

bool parse_scene(const std::string& text, const std::string& id_from_file, Scene& out, std::string& error) {
    out = Scene{};
    Value root;
    if (!toml::parse(text, root, &error)) {
        return false;
    }
    if (!only_known(root, {"id", "title", "save", "place", "card", "expected_spawn", "settle_s", "wait_after_load", "deterministic",
                           "steps"},
                    "scene", error)) {
        return false;
    }
    if (!as_string(root.find("id"), out.id) || out.id != id_from_file) {
        error = "id must be \"" + id_from_file + "\" (the file name)";
        return false;
    }
    if (!as_string(root.find("title"), out.title)) {
        out.title = out.id;
    }
    if ((root.find("save") != nullptr) == (root.find("place") != nullptr)) {
        error = "a scene needs either save or place";
        return false;
    }
    if (root.find("save") && (!as_string(root.find("save"), out.save) || !valid_id(out.save))) {
        error = "save must be a file name in nier_fsr_bench/saves/";
        return false;
    }
    if (root.find("place") && (!as_string(root.find("place"), out.place) || !valid_place(out.place))) {
        error = "place must be \"<phase in hex> <subphase>\"";
        return false;
    }
    if (root.find("card") && !as_string(root.find("card"), out.card)) {
        error = "card must be a string";
        return false;
    }
    if (const Value* spawn = root.find("expected_spawn")) {
        if (!as_vec3(spawn->find("position"), out.spawn)) {
            error = "expected_spawn.position must be [x, y, z]";
            return false;
        }
        if (spawn->find("tolerance_m") && !as_number(spawn->find("tolerance_m"), out.spawn_tolerance_m)) {
            error = "expected_spawn.tolerance_m must be a number";
            return false;
        }
        out.has_spawn = true;
    }
    if (root.find("settle_s") && (!as_number(root.find("settle_s"), out.settle_s) || out.settle_s < 0 ||
                                  out.settle_s > 120)) {
        error = "settle_s must be 0 to 120";
        return false;
    }
    const Value* steps = root.find("steps");
    if (!steps || steps->type != Value::Type::Array || steps->array.empty()) {
        error = "a scene needs at least one [[steps]]";
        return false;
    }
    bool has_segment = false;
    for (size_t i = 0; i < steps->array.size(); ++i) {
        Step step;
        if (!parse_step(steps->array[i], i, step, error)) {
            return false;
        }
        if (step.kind == Step::Kind::Segment) {
            for (const Step& other : out.steps) {
                if (other.kind == Step::Kind::Segment && other.name == step.name) {
                    error = "two segments are named \"" + step.name + "\"";
                    return false;
                }
            }
            has_segment = true;
        }
        out.steps.push_back(std::move(step));
    }
    if (!has_segment) {
        error = "a scene needs at least one segment";
        return false;
    }
    return true;
}

bool parse_preset(const std::string& text, const std::string& id_from_file, Preset& out, std::string& error) {
    out = Preset{};
    Value root;
    if (!toml::parse(text, root, &error)) {
        return false;
    }
    if (!only_known(root, {"id", "title", "scenes", "exit_place"}, "preset", error)) {
        return false;
    }
    if (!as_string(root.find("id"), out.id) || out.id != id_from_file) {
        error = "id must be \"" + id_from_file + "\" (the file name)";
        return false;
    }
    if (!as_string(root.find("title"), out.title)) {
        out.title = out.id;
    }
    if (root.find("exit_place") &&
        (!as_string(root.find("exit_place"), out.exit_place) || !valid_place(out.exit_place))) {
        error = "exit_place must be \"<phase in hex> <subphase>\"";
        return false;
    }
    const Value* scenes = root.find("scenes");
    if (!scenes || scenes->type != Value::Type::Array || scenes->array.empty()) {
        error = "scenes must be a list of scene ids";
        return false;
    }
    for (const Value& s : scenes->array) {
        if (s.type != Value::Type::String || !valid_id(s.string)) {
            error = "scenes must be a list of scene ids";
            return false;
        }
        out.scenes.push_back(s.string);
    }
    return true;
}

}  // namespace bench
