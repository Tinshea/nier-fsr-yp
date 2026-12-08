// The overlay in the game (SPEC_BENCH.md § 10): opens on Ctrl+F10 or from the NAMS menu row, shows the progress HUD
// during a run and the results after it, and blocks the game's input while a screen is open.
//
// Drawn on the game's queue just before Present. With frame generation it goes into its own texture, which
// FidelityFX composes on rendered and generated frames alike (UI resource): it is never interpolated. Nothing is
// created or drawn until it is first shown.
//
// A run only starts from Ctrl+F10, in the game world or on the title screen: from inside a game menu the controller
// would not know where its keys land.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace bench::overlay {

// The game's swap chain and its queue.
void on_swap_chain(ID3D12CommandQueue* queue, IDXGISwapChain* chain);
// Each game Present, before the real one (under the frame generation lock).
void on_present(IDXGISwapChain* chain);
// The NAMS menu row (any thread).
void open_from_menu();

}  // namespace bench::overlay
