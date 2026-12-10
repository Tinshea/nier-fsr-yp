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
// While `on`, the game's XInput reads of the first controller return this state instead of the real one (the replay
// of a recorded act). Installs the hooks if needed. Blocking wins over it.
void feed(bool on, WORD buttons = 0, BYTE right_trigger = 0, SHORT stick_x = 0, SHORT stick_y = 0);
// While `on` (a run), the game's reads of the gamepad return the fed state or a pad at rest, never the player's.
// Installs the hooks if needed. The plugin's own pad reads (Start held stops the run) are not affected.
void guard(bool on);
// While `on`, the game does not see Enter or the gamepad's A button (menu_press.h). Installs the hooks if needed.
void swallow_confirm(bool on);
// Mouse wheel notches received by the window while blocked, since the last call.
float take_wheel();

}  // namespace bench::input_block
