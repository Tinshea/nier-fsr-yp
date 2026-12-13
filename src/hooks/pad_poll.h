// "Skip Empty Controller Slots" (menu, Off by default; notes/bench/b4.md, "Who holds the frame back").
//
// Every frame, the game asks Windows for the state of four controllers on its main thread (game.bin+0x278d10). For a slot with
// no controller, Windows searches its devices each time: 0.11 to 0.13 ms a frame measured, on the thread that sets the FPS.
//
// While it is on, a slot found empty is asked again once a second, and the game is told "not connected" in between. A
// connected controller is asked every time, and for 10 s after its last answer too: a short loss of signal is never made longer.
//
// One pointer of the game's import table (XInputGetState), in memory. It stays in place once put: turned off, every call
// goes straight through. bench/input_block uses the same pointer and must come after this one, or a controller replayed
// by the benchmark would be taken for an empty slot: it calls install() first.
//
// Trials: "on" or "off" in nier_fsr_bench\padpoll.txt goes before the menu, "menu" gives it back.
#pragma once

#include <windows.h>
#include <xinput.h>

#include <cstdint>

namespace hooks::pad_poll {

constexpr uint64_t kAgainMs = 1000;   // between two looks at an empty slot
constexpr uint64_t kGraceMs = 10000;  // after the last answer of a controller

// Present thread, once a frame: follows the menu (`setting`) or the command, reports.
void update(bool setting);

// Puts our function in the import table of `module`, once. False when the import is not there: nothing is changed.
bool install(void* module);

struct Counts {
    uint64_t calls = 0;    // by the game
    uint64_t skipped = 0;  // answered without asking Windows
    uint64_t empty = 0;    // asked, and empty
    double empty_ms = 0;   // time spent in those
};
Counts take();

// For the test.
void set_on(bool on);
void set_clock(uint64_t (*clock)());  // milliseconds

}  // namespace hooks::pad_poll
