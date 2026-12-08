// Jump to a place with the game's own phase change, the one its scripts use (SPEC_BENCH.md § 8.2, research B4).
//
// Found in game.bin (not encrypted) from PhaseJumpAction: jump(manager, phase, subphase) at +0x7613e0, the phase
// table the game loads at +0x13ece24 / +0x13ece38. The call is made at the start of the game's Present, on the
// thread that also runs the game's update and reads input. The only write is one bit of the game's debug flags (no damage).
//
// Research trigger: <plugins>/nier_fsr_bench/jump.txt holding "<phase in hex> <subphase name>", for example
// "200 00_AB_Ruined_City". The file is deleted when read. It may instead hold "nodamage 1" or "nodamage 0" (the
// game's debug flag, the only thing this module writes into the game); a jump turns it on first. Or "camera <name>",
// "camera off", "camera probe" (game_camera.h).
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

// At the start of each Present, before any lock of ours.
void on_present();

}  // namespace bench::game_jump
