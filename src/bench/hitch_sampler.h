// What the game does during small hitches (18 to 45 ms frames), only when nier_fsr_bench/hitches.flag exists at the
// game's first Present (research tool: it slows the game down). notes/bench/b4.md, "Two kinds of hitches".
//
// While a benchmark segment records, a thread of the plugin looks at the game every millisecond and remembers the last
// 128 looks: processor time of every thread, bytes read from disk, and the call chain of the Present thread and of the
// two threads busiest since the previous look (each suspended for a few microseconds; a true unwind, made on a copy of the
// stack once the thread runs again). When a frame turns out to be long, its looks are written to
// nier_fsr_bench/hitches.txt; a normal frame is written every 3 seconds too, to compare. Nothing is written into the game.
//
// Lanes, with lanes.flag instead: who works and who waits. Every look of a segment is kept: the processor time of every thread,
// and the call chain of the Present thread and of the 4 threads that worked most since the segment began, waiting or not.
// Written to nier_fsr_bench/lanes.txt when the segment ends (read with tools/bench/lanes.py).
#pragma once

#include <string>

namespace bench::hitch_sampler {

// `path`: where the report goes. `lanes`: the second mode. Once.
void start(const std::wstring& path, bool lanes = false);
// The game's Present returned (Present thread). `measuring`: a segment records.
void after_present(bool measuring);

}  // namespace bench::hitch_sampler
