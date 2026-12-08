// Keeps the game from seeing input while the overlay is open (SPEC_BENCH.md § 10.3). The game (game.bin) reads the
// keyboard and mouse with DirectInput8, GetAsyncKeyState, GetKeyState and window messages, the gamepad with XInput,
// and moves the cursor with SetCursorPos and ClipCursor: while blocked, those return neutral values or do nothing.
// The hooks go in the game's import table and in the DirectInput device vtables, so the plugin's own calls
// (the overlay polling the keyboard) are not affected.
#pragma once

#include <windows.h>

namespace bench::input_block {

// Installs the hooks once (first call), then switches the block.
void set(HWND window, bool blocked);
bool blocked();
// Mouse wheel notches received by the window while blocked, since the last call.
float take_wheel();

}  // namespace bench::input_block
