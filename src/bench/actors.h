// The characters present in the game, read only (research B4).
//
// The game's entity registry is an array of {u32 handle, record*} entries of 16 bytes at *(game.bin+0x1029860); a record
// holds its object at +0x48. The class is the object's RTTI name (Em.... enemies, Pl.... androids); position at +0x50,
// health and maximum health at +0x858. Every read goes through ReadProcessMemory, so a stale pointer cannot fault.
#pragma once

#include <cstdint>
#include <vector>

namespace bench::actors {

struct Actor {
    uint64_t id = 0;     // the object, the same from one read to the next
    bool enemy = false;  // false: an android (2B, 9S...)
    bool pl0000 = false;  // the class of 2B, the one player_bot.h knows
    float position[3] = {};
    int health = 0, max_health = 0;
};

// Enemies still alive and androids, complete after a few calls. Present thread only. Empty if the game is not the
// expected one.
std::vector<Actor> read();

}  // namespace bench::actors
