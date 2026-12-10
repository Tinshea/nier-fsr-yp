#include "bench/camera_path.h"

#include <cmath>

#include "bench/toml.h"

namespace bench {
namespace {

bool vec3(const json::Value* v, float out[3]) {
    if (!v || v->type != json::Value::Type::Array || v->array.size() != 3) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        const json::Value& n = v->array[i];
        if (n.type != json::Value::Type::Number || !std::isfinite(n.number) || std::fabs(n.number) > 1e5) {
            return false;
        }
        out[i] = static_cast<float>(n.number);
    }
    return true;
}

}  // namespace

void CameraPath::at(double t, float pos[3], float look[3]) const {
    size_t i = 0;
    while (i + 2 < keys.size() && t >= keys[i + 1].t) {
        ++i;
    }
    const CameraKey& a = keys[i];
    const CameraKey& b = keys[i + 1];
    const double span = b.t - a.t;
    const double u = t <= a.t ? 0 : t >= b.t ? 1 : (t - a.t) / span;
    const double u2 = u * u;
    const double u3 = u2 * u;
    // Cubic Hermite, tangents from the neighbouring keys (Catmull-Rom with uneven times).
    const auto interpolate = [&](bool looking, float out[3]) {
        const auto point = [&](size_t k, int axis) {
            return static_cast<double>(looking ? keys[k].look[axis] : keys[k].pos[axis]);
        };
        for (int axis = 0; axis < 3; ++axis) {
            const auto tangent = [&](size_t k) {
                const size_t before = k == 0 ? 0 : k - 1;
                const size_t after = k + 1 == keys.size() ? k : k + 1;
                return (point(after, axis) - point(before, axis)) / (keys[after].t - keys[before].t);
            };
            out[axis] = static_cast<float>((2 * u3 - 3 * u2 + 1) * point(i, axis) + (u3 - 2 * u2 + u) * span * tangent(i) +
                                           (-2 * u3 + 3 * u2) * point(i + 1, axis) + (u3 - u2) * span * tangent(i + 1));
        }
    };
    interpolate(false, pos);
    interpolate(true, look);
}

CameraPath orbit_path(double duration_s, double turn_s, float radius, float height) {
    constexpr double kPerTurn = 24, kTwoPi = 6.283185307179586;
    CameraPath path;
    path.follow = true;
    const int keys = static_cast<int>(std::ceil(duration_s / turn_s * kPerTurn)) + 1;
    for (int i = 0; i < keys; ++i) {
        CameraKey key;
        key.t = i * turn_s / kPerTurn;
        const double angle = i * kTwoPi / kPerTurn;
        key.pos[0] = static_cast<float>(radius * std::cos(angle));
        key.pos[1] = height;
        key.pos[2] = static_cast<float>(radius * std::sin(angle));
        path.keys.push_back(key);
    }
    return path;
}

bool parse_camera_path(const std::string& text, CameraPath& out, std::string& error) {
    out = CameraPath{};
    json::Value root;
    if (!toml::parse(text, root, &error)) {
        return false;
    }
    for (const auto& [key, value] : root.object) {
        if (key != "anchor" && key != "key") {
            error = "unknown key \"" + key + "\"";
            return false;
        }
    }
    if (const json::Value* anchor = root.find("anchor")) {
        if (anchor->type != json::Value::Type::String || (anchor->string != "world" && anchor->string != "follow")) {
            error = "anchor must be \"world\" or \"follow\"";
            return false;
        }
        out.follow = anchor->string == "follow";
    }
    const json::Value* keys = root.find("key");
    if (!keys || keys->type != json::Value::Type::Array || keys->array.size() < 2) {
        error = "a path needs at least two [[key]]";
        return false;
    }
    for (const json::Value& v : keys->array) {
        const std::string where = "key " + std::to_string(out.keys.size() + 1);
        CameraKey k;
        const json::Value* t = v.find("t");
        if (!t || t->type != json::Value::Type::Number || !(t->number >= 0) || t->number > 900) {
            error = where + ": t must be 0 to 900";
            return false;
        }
        k.t = t->number;
        if (out.keys.empty() ? k.t != 0 : k.t <= out.keys.back().t) {
            error = where + ": times start at 0 and increase";
            return false;
        }
        if (!vec3(v.find("pos"), k.pos) || !vec3(v.find("look"), k.look)) {
            error = where + ": pos and look must be [x, y, z]";
            return false;
        }
        const float dx = k.look[0] - k.pos[0], dy = k.look[1] - k.pos[1], dz = k.look[2] - k.pos[2];
        if (dx * dx + dz * dz < 0.01f * (dx * dx + dy * dy + dz * dz) || dx * dx + dy * dy + dz * dz < 0.01f) {
            error = where + ": the view cannot be (nearly) vertical or empty";
            return false;
        }
        out.keys.push_back(k);
    }
    return true;
}

}  // namespace bench
