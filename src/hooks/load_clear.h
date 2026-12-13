// "Smoother Map Loading" (menu, Off by default; notes/bench/b4.md, "A useless clearing of memory").
//
// To load a file, the game takes its size, allocates a block of exactly that size, then reads the whole file into it. NAMS's
// heap clears every block it gives: 10 to 15 ms on the Present thread for the large files of the map, for zeros that the
// file then covers. The game's own heap did not clear.
//
// While it is on, NAMS.exe's import of memset goes through here (one pointer in memory, put back when turned off).
// A clearing is left out only when all of this is true: 1 MB or more, with zeros; the game's file loader is waiting for this very
// allocation (its return address is on the stack); its record says "allocating" and holds this very size. Anything else is
// cleared as usual. The loader is found by its bytes in game.bin, in exactly one place, or nothing is done.
//
// Trials: "on", "check" or "off" in nier_fsr_bench\loadclear.txt goes before the menu, "menu" gives it back. "check": every block is cleared, then marked with 8 bytes in
// each 4 KB; once the game says the file is read, no mark may be left. One mark left turns the option off until the next start.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hooks::load_clear {

enum class Mode { Off, Check, On };

// Present thread, once a frame: follows the menu (`setting`) or the command, checks the blocks whose file has been read,
// reports.
void update(bool setting);

struct Counts {
    uint64_t seen = 0;      // blocks of the file loader
    uint64_t bytes = 0;     // their size
    uint64_t others = 0;    // other clearings of 1 MB or more: done as usual
    uint64_t other_bytes = 0;
    uint64_t verified = 0;  // "check": read, no mark left
    uint64_t lost = 0;      // "check": the loader moved on before we could look
    uint64_t wrong = 0;     // "check": marks left
    double ms = 0;          // time spent clearing them ("check")
};

// For the test: the same parts, without the game.
bool find_loader(const unsigned char* start, size_t size);
void set_mode(Mode mode);
Mode mode();
void* clear(void* block, int value, size_t size);  // what NAMS.exe calls instead of memset
void verify();
Counts take();

}  // namespace hooks::load_clear
