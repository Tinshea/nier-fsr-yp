#include "bench/fight.h"

#include <algorithm>
#include <cmath>
#include <sstream>

#include "bench/toml.h"

namespace bench {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDashFrom_m = 9;     // farther than this, dash instead of running
constexpr double kFacing_deg = 30;    // 2B moves only once the camera faces the enemy this well
constexpr double kNoEnemy_s = 6;      // the fight ends after this long without an enemy
constexpr double kStuck_s = 2.0;      // running this long without getting 1 m closer: the enemy cannot be reached
constexpr double kBack_s = 1.0;       // then 2B steps back, away from the wall (and the camera with her)
constexpr double kIgnore_s = 20;
constexpr double kTurnEvery_s = 0.016;
constexpr double kPixelsPerDegree = 4;
constexpr int kMaxTurn = 60;

std::string json_move(const json::Value& move) {
    // One inline table back to the [[move]] form choreography.h reads.
    std::string out = "[[move]]\n";
    for (const auto& [key, value] : move.object) {
        out += key + " = ";
        out += value.type == json::Value::Type::String ? "\"" + value.string + "\"" : std::to_string(value.number);
        out += "\n";
    }
    return out;
}

}  // namespace

bool parse_fight(const std::string& text, Fight& out, std::string& error) {
    out = Fight{};
    json::Value root;
    if (!toml::parse(text, root, &error)) {
        return false;
    }
    for (const auto& [key, value] : root.object) {
        if (key != "duration_s" && key != "reach_m" && key != "seek_m" && key != "phrase") {
            error = "unknown key \"" + key + "\"";
            return false;
        }
    }
    const auto number = [&](const char* key, double& to, double low, double high) {
        const json::Value* v = root.find(key);
        if (!v) {
            return true;
        }
        if (v->type != json::Value::Type::Number || !(v->number >= low) || v->number > high) {
            error = std::string(key) + " is out of range";
            return false;
        }
        to = v->number;
        return true;
    };
    if (!number("duration_s", out.duration_s, 5, 300) || !number("reach_m", out.reach_m, 1, 20) ||
        !number("seek_m", out.seek_m, 5, 500)) {
        return false;
    }
    const json::Value* phrases = root.find("phrase");
    if (!phrases || phrases->type != json::Value::Type::Array || phrases->array.empty() || phrases->array.size() > 100) {
        error = "a fight needs 1 to 100 [[phrase]]";
        return false;
    }
    for (const json::Value& phrase : phrases->array) {
        const std::string where = "phrase " + std::to_string(out.phrases.size() + 1);
        const json::Value* moves = phrase.find("moves");
        if (!moves || moves->type != json::Value::Type::Array || moves->array.empty()) {
            error = where + ": moves must be a list";
            return false;
        }
        std::string source;
        for (const json::Value& move : moves->array) {
            if (move.type != json::Value::Type::Object) {
                error = where + ": each move is a table";
                return false;
            }
            source += json_move(move);
        }
        Choreography parsed;
        std::string why;
        if (!parse_choreography(source, parsed, why)) {
            error = where + ": " + why;
            return false;
        }
        out.phrases.push_back(std::move(parsed));
    }
    return true;
}

void FightPilot::press(FightInput& out, const std::string& key) {
    if (down_.insert(key).second) {
        out.keys.push_back(Action{Action::Kind::Hold, key});
    }
}

void FightPilot::release(FightInput& out, const std::string& key) {
    if (down_.erase(key)) {
        out.keys.push_back(Action{Action::Kind::Release, key});
    }
}

std::vector<Action> FightPilot::release_all() {
    std::vector<Action> out;
    for (const std::string& key : down_) {
        out.push_back(Action{Action::Kind::Release, key});
    }
    down_.clear();
    return out;
}

FightInput FightPilot::tick(double now, const FightView& view) {
    FightInput out;
    // The nearest enemy, one on 2B's level before a higher or lower one.
    const FightEnemy* target = nullptr;
    double best = 0, distance = 0;
    for (const FightEnemy& e : view.enemies) {
        const auto left_alone = ignored_.find(e.id);
        if (left_alone != ignored_.end() && now < left_alone->second) {
            continue;
        }
        const double flat = std::hypot(e.position[0] - view.self[0], e.position[2] - view.self[2]);
        if (flat > fight_.seek_m) {
            continue;
        }
        const double score = flat + 10 * std::max(0.0, std::fabs(e.position[1] - view.self[1]) - 3.0);
        if (!target || score < best) {
            target = &e;
            best = score;
            distance = flat;
        }
    }
    if (target) {
        last_enemy_s_ = now;
    } else if (back_until_ < 0 && !ignored_.empty()) {
        // Every enemy in range has been given up (a boss alone keeps moving away): try them again.
        for (const FightEnemy& e : view.enemies) {
            if (ignored_.count(e.id) &&
                std::hypot(e.position[0] - view.self[0], e.position[2] - view.self[2]) <= fight_.seek_m) {
                ignored_.clear();
                last_enemy_s_ = now;
                break;
            }
        }
    }
    if (now >= fight_.duration_s || now - last_enemy_s_ > kNoEnemy_s) {
        out.keys = release_all();
        out.over = true;
        return out;
    }

    // Turn the view towards the target. Signed angle between where the camera looks and where the enemy is.
    double error = 0;
    if (target) {
        const double fx = view.camera_forward[0], fz = view.camera_forward[2];
        const double tx = target->position[0] - view.self[0], tz = target->position[2] - view.self[2];
        if (std::hypot(fx, fz) > 1e-3 && std::hypot(tx, tz) > 0.3) {
            error = std::atan2(fx * tz - fz * tx, fx * tx + fz * tz) * 180 / kPi;
        }
        if (std::fabs(error) > 4 && now - last_turn_s_ >= kTurnEvery_s) {
            // Each turn should have brought the enemy closer to the centre. Several in a row that did the opposite:
            // the mouse turns the other way.
            const bool just_turned = last_turn_s_ >= 0 && now - last_turn_s_ < 4 * kTurnEvery_s;
            worse_ = just_turned && std::fabs(error) > std::fabs(turned_error_) + 0.5 ? worse_ + 1 : 0;
            if (worse_ >= 4) {
                sign_ = -sign_;
                worse_ = 0;
            }
            turned_error_ = error;
            last_turn_s_ = now;
            const double pixels = std::clamp(error * kPixelsPerDegree, -double(kMaxTurn), double(kMaxTurn));
            out.mouse_dx = static_cast<int>(std::lround(sign_ * pixels));
        }
    }

    // A phrase in progress is played to its end.
    if (phrase_) {
        while (phrase_action_ < phrase_->actions.size()) {
            const Action& a = phrase_->actions[phrase_action_];
            if (a.kind == Action::Kind::At) {
                phrase_due_ = phrase_start_ + a.ms / 1000.0;
                if (now < phrase_due_) {
                    return out;
                }
            } else if (a.kind == Action::Kind::Hold) {
                press(out, a.key);
            } else if (a.kind == Action::Kind::Release) {
                release(out, a.key);
            }
            ++phrase_action_;
        }
        phrase_ = nullptr;
    }

    // Otherwise: close in, then start the next phrase.
    const double elapsed = now - ticked_s_;
    ticked_s_ = now;
    if (back_until_ >= 0) {
        if (now < back_until_) {
            press(out, "s");
            return out;
        }
        release(out, "s");
        back_until_ = -1;
    }
    // Chasing: is 2B getting there? Only the time she really runs counts.
    if (target && distance > fight_.reach_m) {
        if (target->id != chasing_ || distance < closest_ - 1) {
            chasing_ = target->id;
            closest_ = distance;
            pushed_s_ = 0;
        } else if (down_.count("w")) {
            pushed_s_ += elapsed;
        }
        if (pushed_s_ > kStuck_s) {
            ignored_[target->id] = now + kIgnore_s;
            chasing_ = 0;
            release(out, "w");
            dash_at_ = -1;
            back_until_ = now + kBack_s;
            return out;
        }
    } else {
        chasing_ = 0;
    }
    if (!target || (distance > fight_.reach_m && std::fabs(error) > kFacing_deg)) {
        release(out, "w");
        dash_at_ = -1;
        return out;
    }
    if (distance > fight_.reach_m) {
        if (dash_at_ >= 0) {  // a dash starting: tap, then the second press, held
            if (now >= dash_at_) {
                press(out, "w");
                dash_at_ = -1;
            } else if (now >= dash_at_ - 0.09) {
                release(out, "w");
            }
        } else if (!down_.count("w")) {
            press(out, "w");
            if (distance > kDashFrom_m) {
                dash_at_ = now + 0.17;
            }
        }
        return out;
    }
    release(out, "w");
    dash_at_ = -1;
    phrase_ = &fight_.phrases[phrase_next_];
    phrase_next_ = (phrase_next_ + 1) % fight_.phrases.size();
    ++phrases_started_;
    phrase_start_ = now;
    phrase_action_ = 0;
    return out;
}

int BotPilot::turn(double now, const FightView& view, const float* point, int most) {
    if (now - last_turn_s_ < kTurnEvery_s) {
        return 0;
    }
    const double fx = view.camera_forward[0], fz = view.camera_forward[2];
    const double tx = point[0] - view.self[0], tz = point[2] - view.self[2];
    if (std::hypot(fx, fz) < 1e-3 || std::hypot(tx, tz) < 0.3) {
        return 0;
    }
    const double error = std::atan2(fx * tz - fz * tx, fx * tx + fz * tz) * 180 / kPi;
    if (std::fabs(error) <= 8) {
        return 0;
    }
    last_turn_s_ = now;
    // Never less than 5 pixels: the game ignores smaller moves.
    const int pixels = static_cast<int>(std::clamp(std::fabs(error), 5.0, double(most)));
    return error > 0 ? pixels : -pixels;
}

void BotPilot::walk(double now, const FightView& view, BotOrder& out) {
    out.run = true;
    out.walk = true;
    {
        if (now >= check_s_) {
            const bool stuck = std::hypot(view.self[0] - last_[0], view.self[2] - last_[2]) < 0.6;
            heading_ += stuck ? 2.2 : 0.1;
            std::copy(view.self, view.self + 3, last_);
            check_s_ = now + 1.0;
        }
        out.target[0] = view.self[0] + static_cast<float>(15 * std::cos(heading_));
        out.target[1] = view.self[1];
        out.target[2] = view.self[2] + static_cast<float>(15 * std::sin(heading_));
    }
    out.mouse_dx = turn(now, view, out.target, 12);
}

BotOrder BotPilot::tick(double now, const FightView& view) {
    BotOrder out;
    if (!started_) {
        started_ = true;
        heading_ = std::atan2(view.camera_forward[2], view.camera_forward[0]);
        std::copy(view.self, view.self + 3, last_);
        check_s_ = now + 1.5;
        last_enemy_s_ = now;
    }
    const FightEnemy* target = nullptr;
    double best = 0, distance = 0;
    bool in_range = false;
    for (const FightEnemy& e : view.enemies) {
        const double flat = std::hypot(e.position[0] - view.self[0], e.position[2] - view.self[2]);
        const double height = std::fabs(e.position[1] - view.self[1]);
        if (flat > seek_ || (stroll_ && height > 4)) {
            continue;
        }
        in_range = true;
        const auto left_alone = ignored_.find(e.id);
        if (left_alone != ignored_.end() && now < left_alone->second) {
            continue;
        }
        const double score = flat + 10 * std::max(0.0, height - 3.0);
        if (!target || score < best) {
            target = &e;
            best = score;
            distance = flat;
        }
    }
    if (!stroll_) {
        if (in_range) {
            last_enemy_s_ = now;
            if (!target) {
                ignored_.clear();  // a boss alone keeps moving away: never give everything up
            }
        }
        if (now >= duration_ || now - last_enemy_s_ > kNoEnemy_s) {
            out.over = true;
            return out;
        }
    }
    if (!target) {
        if (stroll_) {
            walk(now, view, out);
        }
        return out;
    }
    out.mouse_dx = turn(now, view, target->position, kMaxTurn);
    if (distance <= reach_) {
        chasing_ = 0;
        if (target->id != in_reach_ || target->health < in_reach_health_) {
            in_reach_ = target->id;
            in_reach_health_ = target->health;
            hit_s_ = now;
        } else if (now - hit_s_ > 6) {
            ignored_[target->id] = now + (stroll_ ? 3 * kIgnore_s : kIgnore_s);
            in_reach_ = 0;
        }
        return out;
    }
    if (target->id != chasing_ || distance < closest_ - 1) {
        chasing_ = target->id;
        closest_ = distance;
        closer_s_ = now;
    } else if (now - closer_s_ > kStuck_s + 0.5) {
        ignored_[target->id] = now + kIgnore_s / 2;
        chasing_ = 0;
        return out;
    }
    out.run = true;
    std::copy(target->position, target->position + 3, out.target);
    return out;
}

}  // namespace bench
