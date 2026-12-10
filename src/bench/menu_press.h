// The option rows "Benchmark" and "Benchmark Results" as buttons: confirming on one acts at once, no list opens.
//
// NAMS rows are lists or On/Off. So the game's settings screen is read (found in b4_s29 and b4_s30, read only): its
// object holds the pulldown state (+0x1b30, 1 closed), the cursor (+0x1cc0) and the number of rows of the page
// (+0x1cc4). It lives in a heap of the game: its pointer is at game.bin+0x1157638 or +0x1157640 depending on the
// launch, it is told apart by the class pointer it carries at +0x18c0 (game.bin+0xcea2c8), and it is cleared when the
// settings are closed. While the cursor is on one of our rows, Enter and the A button are kept from the game
// (input_block::swallow_confirm) and read here instead. A mouse click still opens the list: that opening is seen and
// counts as the press.
#pragma once

#include <cstdint>

namespace bench::menu_press {

enum class Button { None, Start, Results };

// The decision, pure and unit tested.
class Detector {
public:
    // `pulldown` 1 closed, 2 open; `confirm`: Enter or A held; `row`: where our "Benchmark" row is (Results is next).
    Button step(uint32_t pulldown, uint32_t cursor, uint32_t count, bool confirm, uint32_t row, uint32_t rows) {
        const bool ours = count == rows && (cursor == row || cursor == row + 1);
        const bool pressed = ours && pulldown == 1 && armed_ && confirm && !held_;
        const bool opened = ours && pulldown == 2 && last_ == 1;
        armed_ = ours && pulldown == 1;
        held_ = confirm;
        last_ = pulldown;
        return !(pressed || opened) ? Button::None : cursor == row ? Button::Start : Button::Results;
    }
    // Whether Enter and A must be kept from the game after the last step.
    bool swallow() const { return armed_; }

private:
    bool armed_ = false, held_ = false;
    uint32_t last_ = 0;
};

// Present thread, every frame. `allowed`: false while the overlay is open or a run is going.
Button poll(bool allowed);

}  // namespace bench::menu_press
