#include "bench/input_block.h"

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <xinput.h>

#include <atomic>
#include <cstring>

#include "diag/log.h"
#include "hooks/pad_poll.h"
#include "hooks/patch.h"

namespace bench::input_block {
namespace {

std::atomic<bool> g_blocked{false};
std::atomic<bool> g_swallow{false};
std::atomic<bool> g_guard{false};  // a run: the player's pad never reaches the game
std::atomic<unsigned long long> g_fed{0};  // 0: nothing; bit 63 marks a fed state
std::atomic<int> g_wheel{0};
bool g_installed = false;
WNDPROC g_window_proc = nullptr;

SHORT(WINAPI* g_get_async_key_state)(int) = nullptr;
SHORT(WINAPI* g_get_key_state)(int) = nullptr;
BOOL(WINAPI* g_set_cursor_pos)(int, int) = nullptr;
BOOL(WINAPI* g_clip_cursor)(const RECT*) = nullptr;
DWORD(WINAPI* g_xinput_get_state)(DWORD, XINPUT_STATE*) = nullptr;

bool hidden(int key) { return g_blocked || (g_swallow && key == VK_RETURN); }

SHORT WINAPI get_async_key_state_hook(int key) { return hidden(key) ? SHORT(0) : g_get_async_key_state(key); }
SHORT WINAPI get_key_state_hook(int key) { return hidden(key) ? SHORT(0) : g_get_key_state(key); }
BOOL WINAPI set_cursor_pos_hook(int x, int y) { return g_blocked ? TRUE : g_set_cursor_pos(x, y); }
BOOL WINAPI clip_cursor_hook(const RECT* rect) { return g_blocked ? TRUE : g_clip_cursor(rect); }

DWORD WINAPI xinput_get_state_hook(DWORD user, XINPUT_STATE* state) {
    DWORD result = g_xinput_get_state(user, state);
    const unsigned long long fed = g_fed.load();
    if (fed && user == 0 && state && !g_blocked) {
        static std::atomic<DWORD> packet{1};
        state->dwPacketNumber = ++packet;
        state->Gamepad = {};
        state->Gamepad.wButtons = static_cast<WORD>(fed);
        state->Gamepad.bRightTrigger = static_cast<BYTE>(fed >> 16);
        state->Gamepad.sThumbLX = static_cast<SHORT>(static_cast<WORD>(fed >> 24));
        state->Gamepad.sThumbLY = static_cast<SHORT>(static_cast<WORD>(fed >> 40));
        return ERROR_SUCCESS;
    }
    if ((g_blocked || g_guard) && result == ERROR_SUCCESS && state) {
        state->Gamepad = {};  // still connected, nothing pressed
    } else if (g_swallow && result == ERROR_SUCCESS && state) {
        state->Gamepad.wButtons &= static_cast<WORD>(~XINPUT_GAMEPAD_A);
    }
    return result;
}

using GetDeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
using GetDeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD);
constexpr unsigned kGetDeviceState = 9;
constexpr unsigned kGetDeviceData = 10;

HRESULT STDMETHODCALLTYPE get_device_state_hook(void* self, DWORD size, void* data) {
    const HRESULT result = hooks::original_of<GetDeviceStateFn>(self, kGetDeviceState)(self, size, data);
    if (g_blocked && SUCCEEDED(result) && data) {
        std::memset(data, 0, size);
        // A joystick's hat at rest is -1, not 0 (0 means "up").
        if (size == sizeof(DIJOYSTATE) || size == sizeof(DIJOYSTATE2)) {
            auto* pad = static_cast<DIJOYSTATE*>(data);
            for (DWORD& hat : pad->rgdwPOV) hat = static_cast<DWORD>(-1);
        }
    }
    return result;
}

HRESULT STDMETHODCALLTYPE get_device_data_hook(void* self, DWORD size, DIDEVICEOBJECTDATA* data, DWORD* count,
                                               DWORD flags) {
    // The original runs first so that the device buffer is emptied: nothing arrives later.
    const HRESULT result = hooks::original_of<GetDeviceDataFn>(self, kGetDeviceData)(self, size, data, count, flags);
    if (g_blocked && count) {
        *count = 0;
    }
    return result;
}

IDirectInputDevice8W* device_of(IDirectInput8W*);  // types only
IDirectInputDevice8A* device_of(IDirectInput8A*);

// Both character sets have their own vtables. A throw-away device gives them; they are shared by every device.
template <typename Interface>
bool hook_direct_input(const IID& iid) {
    using Create = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
    const HMODULE library = LoadLibraryW(L"dinput8.dll");
    const auto create = library ? reinterpret_cast<Create>(GetProcAddress(library, "DirectInput8Create")) : nullptr;
    Interface* input = nullptr;
    if (!create || FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, iid,
                                 reinterpret_cast<void**>(&input), nullptr))) {
        return false;
    }
    bool ok = false;
    for (const GUID* device_id : {&GUID_SysKeyboard, &GUID_SysMouse}) {
        decltype(device_of(input)) device = nullptr;
        if (SUCCEEDED(input->CreateDevice(*device_id, &device, nullptr))) {
            ok = hooks::patch_vtable(device, kGetDeviceState, reinterpret_cast<void*>(&get_device_state_hook));
            hooks::patch_vtable(device, kGetDeviceData, reinterpret_cast<void*>(&get_device_data_hook));
            device->Release();
        }
    }
    input->Release();
    return ok;
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (g_blocked) {
        if (message == WM_MOUSEWHEEL) {
            g_wheel += GET_WHEEL_DELTA_WPARAM(wparam);
            return 0;
        }
        if (message == WM_INPUT) {
            return DefWindowProcW(window, message, wparam, lparam);
        }
        if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)) {
            return 0;
        }
    }
    return CallWindowProcW(g_window_proc, window, message, wparam, lparam);
}

void hook_window(HWND window) {
    if (window && !g_window_proc) {
        g_window_proc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_proc)));
    }
}

void install() {
    g_installed = true;
    HMODULE game = GetModuleHandleW(L"game.bin");
    if (!game) {
        game = GetModuleHandleW(nullptr);
    }
    const auto import = [&](const char* dll, const char* function, void* detour, auto& original) {
        return hooks::patch_module_import(game, dll, function, detour, reinterpret_cast<void**>(&original));
    };
    const bool keys = import("USER32.dll", "GetAsyncKeyState", reinterpret_cast<void*>(&get_async_key_state_hook),
                             g_get_async_key_state);
    const bool state = import("USER32.dll", "GetKeyState", reinterpret_cast<void*>(&get_key_state_hook), g_get_key_state);
    const bool cursor = import("USER32.dll", "SetCursorPos", reinterpret_cast<void*>(&set_cursor_pos_hook),
                               g_set_cursor_pos);
    const bool clip = import("USER32.dll", "ClipCursor", reinterpret_cast<void*>(&clip_cursor_hook), g_clip_cursor);
    hooks::pad_poll::install(game);  // under ours: a fed controller must not be taken for an empty slot
    const bool pad = import("XINPUT1_4.dll", MAKEINTRESOURCEA(2), reinterpret_cast<void*>(&xinput_get_state_hook),
                            g_xinput_get_state);
    const bool direct_w = hook_direct_input<IDirectInput8W>(IID_IDirectInput8W);
    const bool direct_a = hook_direct_input<IDirectInput8A>(IID_IDirectInput8A);
    diag::log("bench: input block: GetAsyncKeyState %d, GetKeyState %d, SetCursorPos %d, ClipCursor %d, XInput %d, "
              "DirectInput %d/%d",
              keys, state, cursor, clip, pad, direct_w, direct_a);
}

}  // namespace

void feed(bool on, WORD buttons, BYTE right_trigger, SHORT stick_x, SHORT stick_y) {
    if (on && !g_installed) {
        install();
    }
    g_fed = !on ? 0
                : (1ull << 63) | buttons | static_cast<unsigned long long>(right_trigger) << 16 |
                      static_cast<unsigned long long>(static_cast<WORD>(stick_x)) << 24 |
                      static_cast<unsigned long long>(static_cast<WORD>(stick_y)) << 40;
}

void guard(bool on) {
    if (on && !g_installed) {
        install();
    }
    g_guard = on;
}

void swallow_confirm(bool on) {
    if (on && !g_installed) {
        install();
    }
    g_swallow = on;
}

void set(HWND window, bool block) {
    if (block) {
        if (!g_installed) {
            install();
        }
        hook_window(window);
    }
    if (block && !g_blocked) {
        g_wheel = 0;
    }
    g_blocked = block;
}

bool blocked() { return g_blocked; }

float take_wheel() { return static_cast<float>(g_wheel.exchange(0)) / WHEEL_DELTA; }

}  // namespace bench::input_block
