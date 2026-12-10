// Hands 2B over to the game (research B4, SPEC_BENCH.md § 7.4 and § 8.4), in memory only:
//
// - auto chips: Pl0000 has a timed "all auto chips" state (duration +0x17110, time left +0x17114). While both are
//   positive its auto chip update (game.bin+0x50e9a0) turns on the five automatisms, with no chip equipped, no key and
//   no difficulty test there.
// - walking: Pl0000.setRunTarget (+0x4f2750) stores a point at +0x17820 and raises +0x17834; the game's movement code
//   then pushes 2B's stick towards it. clearRunTarget (+0x4807a0) lowers the flags.
//
// Nothing is saved by the game; release() puts every value back.
#pragma once

#include <cstdint>

namespace bench::player_bot {

// True if the game's code is the one these offsets were read from.
bool available();

// `player` must be a Pl0000 object. Called every frame: keeps the auto chips on and, if `go_to` is not null, runs there
// (or walks: +0x17830, setWalkTarget's flag). The run target only moves her while the auto state is on (b4_s28).
void drive(uintptr_t player, const float* go_to, bool walk);

// Puts back what drive() changed. Safe to call at any time.
void release();

}  // namespace bench::player_bot
