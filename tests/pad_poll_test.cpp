// Empty controller slots, through this program's own import table: a false Windows under our function, and above it another
// interception of the same pointer, as bench/input_block does.
#include <windows.h>
#include <xinput.h>

#include <cstdio>

#include "hooks/pad_poll.h"
#include "hooks/patch.h"

#define CHECK(condition)                                     \
    if (!(condition)) {                                      \
        std::printf("line %d: %s\n", __LINE__, #condition); \
        return 1;                                            \
    }

using namespace hooks;

namespace {

uint64_t g_now = 5000;
bool g_there[4] = {};
DWORD g_error = ERROR_DEVICE_NOT_CONNECTED;
unsigned g_asked[4] = {};

uint64_t clock_now() { return g_now; }

DWORD WINAPI windows(DWORD user, XINPUT_STATE* state) {
    if (user >= 4) return ERROR_BAD_ARGUMENTS;
    ++g_asked[user];
    if (!g_there[user]) return g_error;
    *state = {};
    state->dwPacketNumber = g_asked[user];
    state->Gamepad.wButtons = XINPUT_GAMEPAD_B;
    return ERROR_SUCCESS;
}

decltype(&XInputGetState) g_below = nullptr;
bool g_fed = false;
DWORD WINAPI above(DWORD user, XINPUT_STATE* state) {
    const DWORD result = g_below(user, state);
    if (!g_fed || user != 0) return result;
    state->Gamepad.wButtons = XINPUT_GAMEPAD_X;
    return ERROR_SUCCESS;
}

// `frames` frames of 7 ms; how many times Windows was asked for `user`.
unsigned play(unsigned frames, DWORD user, DWORD expected) {
    const unsigned before = g_asked[user];
    for (unsigned i = 0; i < frames; ++i, g_now += 7) {
        for (DWORD pad = 0; pad < 4; ++pad) {
            XINPUT_STATE state{};
            const DWORD result = XInputGetState(pad, &state);
            if (pad == user && result != expected) return ~0u;
            if (result == ERROR_SUCCESS && state.Gamepad.wButtons == 0) return ~0u;
        }
    }
    return g_asked[user] - before;
}

}  // namespace

int main() {
    void* const self = GetModuleHandleW(nullptr);
    void* previous = nullptr;
    constexpr DWORD kNone = ERROR_DEVICE_NOT_CONNECTED;

    CHECK(!pad_poll::install(GetModuleHandleW(L"kernel32.dll")));  // no such import: refused, and may be tried again
    CHECK(patch_module_import(self, "XINPUT1_4.dll", MAKEINTRESOURCEA(2), reinterpret_cast<void*>(&windows), &previous));
    pad_poll::set_clock(&clock_now);
    CHECK(pad_poll::install(self) && pad_poll::install(self));  // once only: a second one would call itself for ever

    // Off: everything goes through.
    CHECK(play(100, 0, kNone) == 100);
    pad_poll::Counts counts = pad_poll::take();
    CHECK(counts.calls == 400 && counts.skipped == 0 && counts.empty == 400 && counts.empty_ms >= 0);

    // On: 10 s, about ten looks a slot, and never two slots in the same frame.
    g_now += 5000;
    play(1, 0, kNone);
    pad_poll::set_on(true);
    g_now += 5000;
    play(1, 0, kNone);
    pad_poll::take();
    const unsigned looks = play(1429, 2, kNone);
    CHECK(looks >= 9 && looks <= 11);
    counts = pad_poll::take();
    CHECK(counts.calls == 4 * 1429 && counts.calls == counts.skipped + counts.empty && counts.empty <= 44);

    // Plugged in: seen within a second, then asked every frame.
    g_there[1] = true;
    unsigned wait = 0;
    XINPUT_STATE state{};
    while (XInputGetState(1, &state) != ERROR_SUCCESS && wait < 2000) g_now += 7, wait += 7;
    CHECK(wait <= 1007);
    CHECK(play(300, 1, ERROR_SUCCESS) == 300);

    // A signal lost for a moment comes back at once; a controller gone for good is left alone after 10 s.
    g_there[1] = false;
    CHECK(play(700, 1, kNone) == 700);
    g_there[1] = true;
    CHECK(play(1, 1, ERROR_SUCCESS) == 1);
    g_there[1] = false;
    CHECK(play(1430, 1, kNone) >= 1427);
    CHECK(play(1000, 1, kNone) <= 8);

    // Any other error is not "empty": asked every time.
    g_error = ERROR_GEN_FAILURE;
    g_now += 2000;
    CHECK(play(50, 3, ERROR_GEN_FAILURE) == 50);
    g_error = kNone;
    CHECK(XInputGetState(4, &state) == ERROR_BAD_ARGUMENTS);

    // The benchmark's controller, above us, is seen at once although slot 0 is empty.
    play(10, 0, kNone);
    CHECK(patch_module_import(self, "XINPUT1_4.dll", MAKEINTRESOURCEA(2), reinterpret_cast<void*>(&above),
                              reinterpret_cast<void**>(&g_below)));
    g_fed = true;
    CHECK(play(50, 0, ERROR_SUCCESS) <= 1);
    g_fed = false;

    // Off again: at once.
    pad_poll::set_on(false);
    CHECK(play(50, 0, kNone) == 50);

    // Slots found empty in the same frame are then looked at in different ones.
    g_now += 100000;
    g_there[0] = g_there[1] = g_there[2] = g_there[3] = true;
    play(1, 0, ERROR_SUCCESS);
    g_there[0] = g_there[1] = g_there[2] = g_there[3] = false;
    g_now += 20000;
    pad_poll::set_on(true);
    play(1, 0, kNone);
    for (unsigned i = 0; i < 1000; ++i, g_now += 7) {
        const unsigned before = g_asked[0] + g_asked[1] + g_asked[2] + g_asked[3];
        for (DWORD pad = 0; pad < 4; ++pad) XInputGetState(pad, &state);
        CHECK(g_asked[0] + g_asked[1] + g_asked[2] + g_asked[3] - before <= 1);
    }
    std::printf("ok\n");
    return 0;
}
