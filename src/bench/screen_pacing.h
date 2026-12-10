// Pacing of the frames sent to the screen (notes/bench/b4.md, "AMD's threads allowed to sleep"). With frame
// generation the game's Present goes to AMD's swap chain, whose presenter thread sends real and generated frames to
// the real DXGI swap chain at times it chooses; the benchmark's frame times do not see those. This times every
// Present of the real swap chain while a segment measures.
#pragma once

#include <dxgi1_2.h>

#include <vector>

namespace bench::screen_pacing {

// The real swap chain made for AMD's swap chain (d3d12_hooks, while framegen::creating()). Hooks its Present.
void on_real_chain(IDXGISwapChain1* chain);

// Measuring starts: forget earlier presents.
void start();
// Measuring ends: the intervals between presents, ms (empty without frame generation).
std::vector<double> take();

}  // namespace bench::screen_pacing
