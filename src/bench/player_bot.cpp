#include "bench/player_bot.h"

#include <windows.h>

#include <cstring>

#include "diag/log.h"

namespace bench::player_bot {
namespace {

constexpr uintptr_t kAutoDuration = 0x17110;  // float, then +4: the time left
constexpr uintptr_t kTarget = 0x17820;        // float[4]
constexpr uintptr_t kWalkRunFlags = 0x17830;  // u32 walk, u32 run
constexpr float kHold_s = 3600;

uintptr_t g_player = 0;  // the object changed, 0: nothing to put back
float g_auto_before[2] = {};

bool write(uintptr_t at, const void* data, size_t size) {
    SIZE_T done = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), data, size, &done) && done == size;
}

bool read(uintptr_t at, void* data, size_t size) {
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), data, size, &done) && done == size;
}

template <size_t N>
bool code_is(uintptr_t at, const uint8_t (&expected)[N]) {
    uint8_t found[N];
    return read(at, found, N) && std::memcmp(found, expected, N) == 0;
}

}  // namespace

bool available() {
    const auto game = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"game.bin"));
    const uint8_t run[] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9, 0x48, 0x81, 0xc1, 0x20, 0x78, 0x01, 0x00};
    const uint8_t stop[] = {0x33, 0xc0, 0x48, 0x89, 0x81, 0x30, 0x78, 0x01, 0x00, 0xc3};
    const uint8_t duration[] = {0xf3, 0x0f, 0x10, 0x8f, 0x10, 0x71, 0x01, 0x00};
    const uint8_t left[] = {0xf3, 0x0f, 0x10, 0x87, 0x14, 0x71, 0x01, 0x00};
    return game && code_is(game + 0x4f2750, run) && code_is(game + 0x4807a0, stop) && code_is(game + 0x50eccc, duration) &&
           code_is(game + 0x50ecd9, left);
}

void drive(uintptr_t player, const float* go_to, bool walk) {
    if (player != g_player) {
        release();  // another act, another object
        if (!read(player + kAutoDuration, g_auto_before, sizeof g_auto_before)) {
            return;
        }
        g_player = player;
        diag::log("bench: bot: the game's auto chips drive 2B (before: %.1f, %.1f)", g_auto_before[0], g_auto_before[1]);
    }
    const float hold[2] = {kHold_s, kHold_s};
    write(player + kAutoDuration, hold, sizeof hold);
    const uint32_t flags[2] = {go_to && walk ? 1u : 0u, go_to && !walk ? 1u : 0u};
    if (go_to) {
        const float point[4] = {go_to[0], go_to[1], go_to[2], 1};
        write(player + kTarget, point, sizeof point);
    }
    write(player + kWalkRunFlags, flags, sizeof flags);
}

void release() {
    if (!g_player) {
        return;
    }
    // The object may be gone (another place was loaded): only write if it still holds what drive() left there.
    float now[2] = {};
    if (read(g_player + kAutoDuration, now, sizeof now) && now[0] == kHold_s) {
        const uint32_t flags[2] = {0, 0};
        write(g_player + kWalkRunFlags, flags, sizeof flags);
        write(g_player + kAutoDuration, g_auto_before, sizeof g_auto_before);
    }
    g_player = 0;
}

}  // namespace bench::player_bot
