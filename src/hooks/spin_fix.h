// "Idle Worker Sleep" (menu, On by default; notes/bench/b4.md, "NAMS workers parked sooner"): NAMS.exe's two
// rendering workers (d3d12-commands, d3d12-record) yield in a loop until they have found no job for 10 ms, and only
// then park; with a frame every 5 to 9 ms they never park and each keeps a CPU core busy. While the option is on,
// one byte of each of the two 10 ms constants is changed so that they park after about 0.23 ms
// (0x00989680 ns -> 0x00038680 ns); it is put back when the option is turned off (or nier_fsr_spinwait.flag exists).
// The two places are found by their bytes in NAMS.exe's code; if there are not exactly two, nothing is written.
#pragma once

namespace hooks::spin_fix {

// Present thread, once a frame: follows the flag.
void update();

}  // namespace hooks::spin_fix
