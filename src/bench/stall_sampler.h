// Stall research (notes/bench/b4.md, "What the stutters are"), only when nier_fsr_bench/stalls.flag (every frame of
// 40 ms or more), hitches.flag (18 ms or more, looked at from 13 ms on, every 1 to 2 ms: slows the game down even more)
// or freezes.flag (only frames of 200 ms or more, cheap enough to leave on) exists at the
// game's first Present (it slows the game down): while a benchmark segment records and no Present has
// come for 30 ms, a thread of the plugin looks at what the game's threads are doing, every 5 ms or so. For each busy
// thread (and the Present thread) it suspends the thread for a few microseconds, copies its registers and the top of
// its stack, and resumes it. Nothing is written into the game. Addresses found on the stack that fall in a loaded
// module are kept as "module+offset" (return address candidates, not a true unwind).
//
// Each stall of 40 ms or more gets one block in nier_fsr_bench/stalls.txt: when, how long, resources and pipelines
// the game created meanwhile (and the time it took), bytes read from disk, then the samples.
//
// CPU profile, only when nier_fsr_bench/profile.flag exists at the game's first Present: for each act measured and
// each act loading, the CPU time of every game thread and where the busiest ones are (sampled every 2 ms). One block
// per phase in nier_fsr_bench/profile.txt.
#pragma once

namespace bench::stall_sampler {

// The game's Present returned (Present thread). Starts the sampler thread on first call.
void after_present();

}  // namespace bench::stall_sampler
