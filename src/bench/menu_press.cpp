#include "bench/menu_press.h"

#include <windows.h>
#include <xinput.h>

#include "bench/input_block.h"
#include "diag/log.h"
#include "menu/menu.h"

namespace bench::menu_press {
namespace {

bool read(const void* from, void* to, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), from, to, size, &got) && got == size;
}

// The plugin's own calls are not hooked: it sees what the game is not given.
bool confirm_held() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    if (process != GetCurrentProcessId()) return false;
    if (GetAsyncKeyState(VK_RETURN) & 0x8000) return true;
    using Get = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    static const Get get = [] {
        const HMODULE library = LoadLibraryW(L"xinput1_4.dll");
        return library ? reinterpret_cast<Get>(GetProcAddress(library, "XInputGetState")) : nullptr;
    }();
    XINPUT_STATE state{};
    return get && get(0, &state) == ERROR_SUCCESS && (state.Gamepad.wButtons & XINPUT_GAMEPAD_A);
}

// Pulldown state, cursor and rows of the settings screen; false when it is not open.
bool settings_screen(uint32_t& pulldown, uint32_t place[2]) {
    const auto* game = reinterpret_cast<const uint8_t*>(GetModuleHandleW(L"game.bin"));
    if (!game || !menu::bench_row_seen()) return false;
    for (const size_t slot : {size_t{0x1157640}, size_t{0x1157638}}) {
        const uint8_t* screen = nullptr;
        const uint8_t* kind = nullptr;
        if (read(game + slot, &screen, sizeof screen) && screen && read(screen + 0x18c0, &kind, sizeof kind) &&
            kind == game + 0xcea2c8) {
            return read(screen + 0x1b30, &pulldown, sizeof pulldown) && read(screen + 0x1cc0, place, 2 * sizeof place[0]);
        }
    }
    return false;
}

}  // namespace

Button poll(bool allowed) {
    static Detector detector;
    static bool swallowing = false;
    uint32_t pulldown = 0, place[2] = {};
    const bool open = allowed && settings_screen(pulldown, place);
    const bool confirm = (open || swallowing) && confirm_held();
    const Button button = detector.step(pulldown, place[0], place[1], confirm, menu::kBenchRowIndex,
                                        menu::kBenchPageRows);
    // Kept until the key is up again, so the game never sees the end of the press.
    const bool swallow = detector.swallow() || (swallowing && confirm);
    if (swallow != swallowing) {
        swallowing = swallow;
        input_block::swallow_confirm(swallow);
    }
    if (button != Button::None) {
        diag::log("bench: the %s row of the options was pressed%s",
                  button == Button::Start ? "Benchmark" : "Benchmark Results", pulldown == 2 ? " (list opened)" : "");
    }
    return button;
}

}  // namespace bench::menu_press
