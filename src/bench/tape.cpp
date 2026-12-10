#include "bench/tape.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace bench {
namespace {

constexpr double kAheadS = 0.4;      // 2B aims at where the player was this much later
constexpr float kThere = 0.35f;      // closer than this to that point: no correction
constexpr float kClose = 0.5f;       // closer than this to where the player was now: the stick as it was
constexpr float kBehind = 2.5f;      // farther than this: full stick to catch up
constexpr double kRunSpeed = 2.8;    // m/s: faster than this was running
constexpr float kWalkStick = 0.45f, kIdleStick = 0.3f, kFull = 32767;
constexpr double kTapS = 0.06;

float flat(const float a[3], const float b[3]) { return std::hypot(a[0] - b[0], a[2] - b[2]); }

}  // namespace

std::string write_tape(const Tape& tape) {
    std::string out = "# nier_fsr tape 1: t, 2B x y z, camera x y z, look x y z, pad, rt, stick x y, keys\n";
    char line[256];
    for (const Sample& s : tape.samples) {
        snprintf(line, sizeof line, "%.3f %.2f %.2f %.2f %.3f %.3f %.3f %.3f %.3f %.3f %u %d %d %d %u\n", s.t,
                 s.player[0], s.player[1], s.player[2], s.eye[0], s.eye[1], s.eye[2], s.look[0], s.look[1], s.look[2],
                 s.pad, s.rt, s.stick_x, s.stick_y, s.keys);
        out += line;
    }
    return out;
}

bool parse_tape(const std::string& text, Tape& out) {
    out = Tape{};
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::istringstream fields(line);
        Sample s;
        fields >> s.t >> s.player[0] >> s.player[1] >> s.player[2] >> s.eye[0] >> s.eye[1] >> s.eye[2] >> s.look[0] >>
            s.look[1] >> s.look[2] >> s.pad >> s.rt >> s.stick_x >> s.stick_y >> s.keys;
        if (!fields || (!out.samples.empty() && !(s.t > out.samples.back().t))) {
            continue;
        }
        out.samples.push_back(s);
    }
    return out.samples.size() >= 2;
}

CameraPath camera_of(const Tape& tape) {
    CameraPath path;
    for (const Sample& s : tape.samples) {
        CameraKey key;
        key.t = path.keys.empty() ? 0 : s.t;  // a path starts at 0
        for (int i = 0; i < 3; ++i) {
            key.pos[i] = s.eye[i];
            key.look[i] = s.look[i];
        }
        path.keys.push_back(key);
    }
    return path;
}

void TapePilot::set(TapeOrder& out, const std::string& key, bool down) {
    const auto held = std::find(down_.begin(), down_.end(), key);
    if (down == (held != down_.end())) {
        return;
    }
    if (down) {
        down_.push_back(key);
    } else {
        down_.erase(held);
    }
    out.keys.push_back({down ? Action::Kind::Hold : Action::Kind::Release, key, 0, 0, 0});
}

void TapePilot::controls(const Sample& s, TapeOrder& out) {
    const uint16_t now = s.keys;
    const uint16_t changed = static_cast<uint16_t>(now ^ buttons_);
    const struct {
        uint16_t bit;
        const char* key;
    } kPlain[] = {{kKeyLight, "lmb"}, {kKeyHeavy, "rmb"}, {kKeyJump, "space"}, {kKeyFire, "shift"}, {kKeyLock, "q"}};
    for (const auto& p : kPlain) {
        if (changed & p.bit) {
            set(out, p.key, (now & p.bit) != 0);
        }
    }
    if ((changed & kKeySwitch) && (now & kKeySwitch)) {  // the other weapon set: alt, then up
        set(out, "alt", true);
        later_.push_back({s.t + kTapS, true, "up"});
        later_.push_back({s.t + 0.2, false, "up"});
        later_.push_back({s.t + 0.2, false, "alt"});
    }
    buttons_ = now;
    // The buttons of every sample passed since the last tick, so a short press is not lost.
    out.buttons |= static_cast<uint16_t>(s.pad & ~(kPadStart | kPadBack));
    out.rt = std::max(out.rt, s.rt);
}

std::vector<Action> TapePilot::release_all() {
    TapeOrder out;
    while (!down_.empty()) {
        set(out, down_.back(), false);
    }
    later_.clear();
    return out.keys;
}

TapeOrder flight_order(double t) {
    constexpr double kTwoPi = 6.283185307179586;
    TapeOrder out;
    out.stick_x = static_cast<int>(30000 * std::sin(kTwoPi * t / 3.2));
    out.stick_y = static_cast<int>(20000 * std::sin(kTwoPi * t / 4.7));
    out.buttons = kPadRB;
    if (std::fmod(t, 1.1) < 0.12) out.buttons |= kPadX;
    if (std::fmod(t, 3.7) < 0.15) out.rt = 255;
    return out;
}

TapeOrder TapePilot::tick(double now_s, const float self[3], const float forward[3]) {
    TapeOrder out;
    if (now_s >= tape_.duration()) {
        out.keys = release_all();
        out.over = true;
        return out;
    }
    const bool passed = next_ < tape_.samples.size() && tape_.samples[next_].t <= now_s;
    while (next_ < tape_.samples.size() && tape_.samples[next_].t <= now_s) {
        controls(tape_.samples[next_++], out);
    }
    if (!passed && next_ > 0) {  // between two samples: the last one still holds
        out.buttons = static_cast<uint16_t>(tape_.samples[next_ - 1].pad & ~(kPadStart | kPadBack));
        out.rt = tape_.samples[next_ - 1].rt;
    }
    for (size_t i = 0; i < later_.size();) {
        if (later_[i].at <= now_s) {
            set(out, later_[i].key, later_[i].down);
            later_.erase(later_.begin() + i);
        } else {
            ++i;
        }
    }
    const auto at = [&](double t) -> const Sample& {
        auto found = std::lower_bound(tape_.samples.begin(), tape_.samples.end(), t,
                                      [](const Sample& s, double v) { return s.t < v; });
        return found == tape_.samples.end() ? tape_.samples.back() : *found;
    };
    const Sample& here = at(now_s);
    const Sample& ahead = at(now_s + kAheadS);
    out.off = flat(self, here.player);

    // The direction on the ground the player pushed, from their stick and their camera.
    // Seen from above, "right" of a forward (x, z) is (-z, x): within 1 degree of what 2B did on the recordings.
    float fx = here.look[0] - here.eye[0], fz = here.look[2] - here.eye[2];
    float n = std::max(std::hypot(fx, fz), 1e-6f);
    fx /= n;
    fz /= n;
    const float sx = here.stick_x / kFull, sy = here.stick_y / kFull;
    float x = sy * fx - sx * fz, z = sy * fz + sx * fx;
    float push = std::min(std::hypot(x, z), 1.0f);
    const float distance = flat(self, ahead.player);
    if (out.off > kClose && distance > kThere) {  // drifted: steer back to the recorded way
        x = ahead.player[0] - self[0];
        z = ahead.player[2] - self[2];
        const double speed = ahead.t > here.t ? flat(here.player, ahead.player) / (ahead.t - here.t) : 0;
        if (out.off > kBehind) {
            push = 1;
        } else if (push < kIdleStick) {
            push = speed < kRunSpeed ? kWalkStick : 1;
        }
    } else if (push < kIdleStick) {
        push = 0;
    }
    n = std::hypot(x, z);
    if (push > 0 && n > 1e-6f) {  // the same direction, as a stick for the camera in use
        x /= n;
        z /= n;
        float cx = forward[0], cz = forward[2];
        const float c = std::max(std::hypot(cx, cz), 1e-6f);
        cx /= c;
        cz /= c;
        out.stick_x = static_cast<int>(std::lround((z * cx - x * cz) * push * kFull));
        out.stick_y = static_cast<int>(std::lround((x * cx + z * cz) * push * kFull));
    }
    return out;
}

}  // namespace bench
