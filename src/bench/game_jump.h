// Jump to a place with the game's own phase change, the one its scripts use (SPEC_BENCH.md § 8.2, research B4).
//
// Found in game.bin (not encrypted) from PhaseJumpAction: jump(manager, phase, subphase) at +0x7613e0, the phase
// table the game loads at +0x13ece24 / +0x13ece38. The call is made at the start of the game's Present, on the
// thread that also runs the game's update and reads input. The only write is one bit of the game's debug flags (no damage).
//
// Research trigger: <plugins>/nier_fsr_bench/jump.txt holding "<phase in hex> <subphase name>", for example
// "200 00_AB_Ruined_City". The file is deleted when read. It may instead hold "nodamage 1" or "nodamage 0" (the
// game's debug flag, the only thing this module writes into the game); a jump turns it on first. Or "camera <name>",
// "camera off", "camera probe" (game_camera.h), or "choreo <name>", "choreo off" (choreography.h): 2B's moves played
// with the camera path they name; or "fight <name>", "fight off" (fight.h): the pilot aims at the enemies it reads
// (actors.h). Any input of the player stops them.
#pragma once

#include <cstdint>
#include <string>

namespace bench::game_jump {

struct Request {
    uint32_t phase = 0;
    std::string subphase;
};

// "200 00_AB_Ruined_City" (the phase may start with 0x). False if the text is not that.
bool parse(const std::string& text, Request& out);

// Present thread. Jumps (with the game's no-damage flag on); false, and a log line, if refused.
bool go(const Request& request);
// The game's debug flag DBG_PLAYER_NO_DAMAGE: the benchmark clears it when it is done.
void set_no_damage(bool on);
// The fight pilot for the controller, which has started the driver and watches the player's input itself.
bool start_fight(const std::string& name);
bool start_stroll();
// Recordings (tape.h): nier_fsr_bench/recordings/<scene>.tape. start_replay is false if there is none.
void start_record(const std::string& scene);
// `orbit`: instead of the recorded camera, one turning around 2B (the fights).
bool start_replay(const std::string& scene, bool orbit);
// Reads and parses the recording of `scene` ahead (when the run starts), so that start_replay does no file work.
void preload_replay(const std::string& scene);
// Plays the flight unit (tape.h) until stop_act().
void start_flight();
void stop_act();     // the fight, stroll, replay or recording; a recording is written
void drop_record();  // an aborted run: the recording is not kept

// At the start of each Present, before any lock of ours.
void on_present();

}  // namespace bench::game_jump
