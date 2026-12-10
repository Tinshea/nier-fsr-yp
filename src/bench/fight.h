// A fight pilot (SPEC_BENCH.md § 7.4): turns the game's camera to the nearest enemy, closes in, and only when in reach
// plays the next "phrase" of moves. Pure code, unit tested: it is given positions and returns key and mouse events.
//
//   duration_s = 40
//   reach_m = 3.5                 # phrases start within this distance
//   seek_m = 30                   # farther enemies are not part of the fight
//   [[phrase]]
//   moves = [ { t = 0.0, do = "combo", hits = "LLL" }, { t = 1.0, do = "heavy_attack" } ]
//
// Moves are those of choreography.h. Phrases are played in order, then again from the first.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bench/choreography.h"

namespace bench {

struct Fight {
    double duration_s = 40;
    double reach_m = 3.5;
    double seek_m = 30;
    std::vector<Choreography> phrases;
};

bool parse_fight(const std::string& text, Fight& out, std::string& error);

struct FightEnemy {
    uint64_t id = 0;  // the same for the same enemy from one tick to the next
    float position[3] = {};
    int health = 0;
};

struct FightView {
    float self[3] = {};                      // 2B
    float camera_forward[3] = {};            // from the game's camera to its target
    std::vector<FightEnemy> enemies;         // the living ones
};

struct FightInput {
    std::vector<Action> keys;  // Hold and Release, in order
    int mouse_dx = 0;
    bool over = false;         // duration reached, or no enemy for a while; every key has been released
};

class FightPilot {
public:
    explicit FightPilot(Fight fight) : fight_(std::move(fight)) {}
    // `now_s`: seconds since the start, never decreasing.
    FightInput tick(double now_s, const FightView& view);
    // Releases for every key still down.
    std::vector<Action> release_all();
    size_t phrases_started() const { return phrases_started_; }

private:
    void press(FightInput& out, const std::string& key);
    void release(FightInput& out, const std::string& key);

    Fight fight_;
    std::set<std::string> down_;
    const Choreography* phrase_ = nullptr;
    size_t phrase_next_ = 0, phrase_action_ = 0, phrases_started_ = 0;
    double phrase_start_ = 0, phrase_due_ = 0;
    double dash_at_ = -1;      // second press of the approach dash
    double last_enemy_s_ = 0;
    // An enemy 2B does not get closer to (behind a wall) is left alone for a while.
    std::map<uint64_t, double> ignored_;  // until when
    uint64_t chasing_ = 0;
    double closest_ = 0, pushed_s_ = 0, ticked_s_ = 0;  // time spent running without getting closer
    double back_until_ = -1;   // stepping away from the wall that stopped 2B
    double last_turn_s_ = -1;
    double sign_ = 1;          // which way the mouse turns the view: corrected if the error grows
    double turned_error_ = 0;  // the error at the last turn
    int worse_ = 0;
};

// Where 2B should run while the game's auto chips do the fighting (player_bot.h), and where the view should turn.
// Pure code, unit tested.
//   fight: towards the nearest enemy until in reach; one she gets no closer to is left alone for a while.
//   stroll: walks straight ahead in a slow curve, turning away when she stops making headway. An enemy that comes close
//   is fought first.
//   In both, an enemy in reach whose health does not move (a friendly machine) is left alone for a while.
struct BotOrder {
    bool run = false;   // towards `target`
    bool walk = false;  // instead of running
    float target[3] = {};
    int mouse_dx = 0;
    bool over = false;  // fight only: duration reached, or no enemy for a while
};

class BotPilot {
public:
    static BotPilot fighter(const Fight& fight) { return BotPilot(false, fight.duration_s, fight.reach_m, fight.seek_m); }
    static BotPilot stroller() { return BotPilot(true, 0, 5, 12); }
    BotOrder tick(double now_s, const FightView& view);

private:
    BotPilot(bool stroll, double duration, double reach, double seek)
        : stroll_(stroll), duration_(duration), reach_(reach), seek_(seek) {}
    int turn(double now_s, const FightView& view, const float* point, int most);
    void walk(double now_s, const FightView& view, BotOrder& out);

    uint64_t in_reach_ = 0;  // watched for a loss of health
    int in_reach_health_ = 0;
    double hit_s_ = 0;

    bool stroll_;
    double duration_, reach_, seek_;
    double last_enemy_s_ = 0;
    std::map<uint64_t, double> ignored_;  // until when
    uint64_t chasing_ = 0;
    double closest_ = 0, closer_s_ = 0;   // when she last got closer
    double heading_ = 0, check_s_ = 0, last_turn_s_ = -1;
    float last_[3] = {};
    bool started_ = false;
};

}  // namespace bench
