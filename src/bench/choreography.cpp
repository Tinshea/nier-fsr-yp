#include "bench/choreography.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "bench/toml.h"

namespace bench {
namespace {

constexpr int kTap = 80;          // how long a tapped key stays down
constexpr int kSecondJump = 300;  // between the two presses of a double jump
constexpr int kSecondDodge = 170; // between the two presses of a dodge
constexpr int kBetweenHits = 300;

struct Press {
    int from = 0, to = 0;  // milliseconds from the start
    std::string key;
    size_t move = 0;
};

const char* direction_key(const std::string& dir) {
    if (dir == "forward") return "w";
    if (dir == "back") return "s";
    if (dir == "left") return "a";
    if (dir == "right") return "d";
    return nullptr;
}

bool text_of(const json::Value& table, const char* key, std::string& out) {
    const json::Value* v = table.find(key);
    if (!v || v->type != json::Value::Type::String) {
        return false;
    }
    out = v->string;
    return true;
}

// The key presses of one move. False: `error` says why.
bool expand(const json::Value& move, int at, std::vector<Press>& out, std::string& error) {
    std::string what;
    if (!text_of(move, "do", what)) {
        error = "do is missing";
        return false;
    }
    const bool needs_dir = what == "run" || what == "dodge" || what == "dash";
    const bool needs_s = what == "run" || what == "glide" || what == "pod_fire" || what == "dash";
    const bool needs_hits = what == "combo";
    for (const auto& [key, value] : move.object) {
        if (key != "t" && key != "do" && !(key == "dir" && needs_dir) && !(key == "s" && needs_s) &&
            !(key == "hits" && needs_hits)) {
            error = "unknown key \"" + key + "\" for \"" + what + "\"";
            return false;
        }
    }
    int held = 0;
    if (needs_s) {
        const json::Value* s = move.find("s");
        if (!s || s->type != json::Value::Type::Number || !(s->number >= 0.1) || s->number > 60) {
            error = "s must be 0.1 to 60";
            return false;
        }
        held = static_cast<int>(std::lround(s->number * 1000));
    }
    const char* direction = nullptr;
    if (needs_dir) {
        std::string dir;
        if (!text_of(move, "dir", dir) || !(direction = direction_key(dir))) {
            error = "dir must be forward, back, left or right";
            return false;
        }
    }
    const auto press = [&](const char* key, int from, int length) { out.push_back({from, from + length, key, 0}); };
    if (what == "run") {
        press(direction, at, held);
    } else if (what == "dash") {
        press(direction, at, kTap);
        press(direction, at + kSecondDodge, held);
    } else if (what == "switch_weapon") {
        press("alt", at, 200);
        press("up", at + 60, kTap);
    } else if (what == "dodge") {
        press(direction, at, kTap);
        press(direction, at + kSecondDodge, kTap);
    } else if (what == "jump") {
        press("space", at, kTap);
    } else if (what == "double_jump" || what == "glide") {
        press("space", at, kTap);
        press("space", at + kSecondJump, what == "glide" ? held : kTap);
    } else if (what == "light_attack") {
        press("lmb", at, kTap);
    } else if (what == "heavy_attack") {
        press("rmb", at, kTap);
    } else if (what == "combo") {
        std::string hits;
        if (!text_of(move, "hits", hits) || hits.empty() || hits.size() > 20 ||
            hits.find_first_not_of("LH") != std::string::npos) {
            error = "hits must be 1 to 20 letters L or H";
            return false;
        }
        for (size_t i = 0; i < hits.size(); ++i) {
            press(hits[i] == 'L' ? "lmb" : "rmb", at + static_cast<int>(i) * kBetweenHits, kTap);
        }
    } else if (what == "pod_fire") {
        press("shift", at, held);
    } else if (what == "lock_on") {
        press("q", at, kTap);
    } else {
        error = "unknown move \"" + what + "\"";
        return false;
    }
    return true;
}

}  // namespace

bool parse_choreography(const std::string& text, Choreography& out, std::string& error) {
    out = Choreography{};
    json::Value root;
    if (!toml::parse(text, root, &error)) {
        return false;
    }
    for (const auto& [key, value] : root.object) {
        if (key != "camera" && key != "move") {
            error = "unknown key \"" + key + "\"";
            return false;
        }
    }
    if (root.find("camera") && (!text_of(root, "camera", out.camera) || !valid_id(out.camera))) {
        error = "camera must be a path name";
        return false;
    }
    const json::Value* moves = root.find("move");
    if (!moves || moves->type != json::Value::Type::Array || moves->array.empty() || moves->array.size() > 500) {
        error = "a choreography needs 1 to 500 [[move]]";
        return false;
    }
    std::vector<Press> presses;
    for (size_t i = 0; i < moves->array.size(); ++i) {
        const json::Value& move = moves->array[i];
        const std::string where = "move " + std::to_string(i + 1);
        const json::Value* t = move.find("t");
        if (!t || t->type != json::Value::Type::Number || !(t->number >= 0) || t->number > 900) {
            error = where + ": t must be 0 to 900";
            return false;
        }
        std::vector<Press> added;
        std::string why;
        if (!expand(move, static_cast<int>(std::lround(t->number * 1000)), added, why)) {
            error = where + ": " + why;
            return false;
        }
        for (Press& p : added) {
            p.move = i + 1;
            presses.push_back(p);
        }
    }
    std::stable_sort(presses.begin(), presses.end(), [](const Press& a, const Press& b) { return a.from < b.from; });
    std::map<std::string, int> down_until;
    // Events in time order; at the same instant, releases come before presses.
    std::multimap<std::pair<int, int>, Action> events;
    int end = 0;
    for (const Press& p : presses) {
        const auto found = down_until.find(p.key);
        if (found != down_until.end() && p.from <= found->second) {
            error = "move " + std::to_string(p.move) + ": presses \"" + p.key + "\" while it is still down";
            return false;
        }
        down_until[p.key] = p.to;
        end = std::max(end, p.to);
        events.insert({{p.from, 1}, Action{Action::Kind::Hold, p.key}});
        events.insert({{p.to, 0}, Action{Action::Kind::Release, p.key}});
    }
    Action start;
    start.kind = Action::Kind::At;
    out.actions.push_back(start);  // the origin of the times
    int now = 0;
    for (const auto& [when, action] : events) {
        if (when.first != now) {
            now = when.first;
            Action wait;
            wait.kind = Action::Kind::At;
            wait.ms = now;
            out.actions.push_back(wait);
        }
        out.actions.push_back(action);
    }
    out.duration_s = end / 1000.0;
    return true;
}

}  // namespace bench
