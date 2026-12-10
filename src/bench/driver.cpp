#include "bench/driver.h"

#include <xinput.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include "bench/input_block.h"
#include "diag/log.h"

namespace bench::driver {
namespace {
constexpr int kMousePixels = 5;  // the smallest move per event the game reacts to (3 did, 2 did not)

std::atomic<HWND> g_window{nullptr};

std::mutex g_mutex;
std::condition_variable g_changed;
std::deque<Action> g_queue;
bool g_playing = false;
bool g_stop = false;
std::set<std::string> g_held;  // keys held by Hold actions (action thread)

std::atomic<bool> g_running{false};
std::atomic<bool> g_user_input{false};
std::atomic<bool> g_focus_lost{false};
std::atomic<bool> g_player_plays{false};
std::mutex g_what_mutex;
std::string g_what;

std::thread g_actions;
std::thread g_watch;
std::atomic<DWORD> g_watch_id{0};

void note_user_input(const char* what) {
    if (!g_user_input.exchange(true)) {
        {
            const std::lock_guard lock(g_what_mutex);
            g_what = what;
        }
        diag::log("bench: player input (%s): the run stops", what);
    }
}

bool game_in_front() {
    const HWND window = g_window.load();
    if (!window) {
        return false;
    }
    const HWND front = GetForegroundWindow();
    return front == window || GetAncestor(front, GA_ROOTOWNER) == window;
}

void send_key(unsigned scan, bool up) {
    INPUT in{};
    if (scan & 0x200) {  // a mouse button
        constexpr DWORD kDown[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
        constexpr DWORD kUp[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
        const unsigned button = (scan & 0xFF) - 1;
        if (button > 2) {
            return;
        }
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = up ? kUp[button] : kDown[button];
        in.mi.dwExtraInfo = kMarker;
        SendInput(1, &in, sizeof(in));
        return;
    }
    in.type = INPUT_KEYBOARD;
    in.ki.wScan = static_cast<WORD>(scan & 0xFF);
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0) | ((scan & 0x100) ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = kMarker;
    SendInput(1, &in, sizeof(in));
}

void send_mouse(int dx, int dy) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dwExtraInfo = kMarker;
    SendInput(1, &in, sizeof(in));
}

// Waits up to `ms` unless stopping or cancelled. False: stop.
bool pause_for(int ms, unsigned long long generation);
std::atomic<unsigned long long> g_generation{0};

bool pause_for(int ms, unsigned long long generation) {
    std::unique_lock lock(g_mutex);
    return !g_changed.wait_for(lock, std::chrono::milliseconds(ms),
                               [&] { return g_stop || g_generation.load() != generation; });
}

void release_held() {
    for (const std::string& key : g_held) {
        send_key(scan_code(key), true);
    }
    g_held.clear();
}

// Before each input: the game must be in front.
bool allowed() {
    if (game_in_front()) {
        return true;
    }
    if (!g_focus_lost.exchange(true)) {
        diag::log("bench: the game lost the foreground: no input sent, the run stops");
    }
    return false;
}

// Origin of the At actions (action thread): times stay exact however long each wait really lasted.
std::chrono::steady_clock::time_point g_origin;

void play(const Action& a, unsigned long long generation) {
    switch (a.kind) {
        case Action::Kind::At: {
            if (a.ms == 0) {
                g_origin = std::chrono::steady_clock::now();
                break;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                g_origin + std::chrono::milliseconds(a.ms) - std::chrono::steady_clock::now());
            if (left.count() > 0) {
                pause_for(static_cast<int>(left.count()), generation);
            }
            break;
        }
        case Action::Kind::Sleep:
            pause_for(a.ms, generation);
            break;
        case Action::Kind::Tap:
            if (allowed()) {
                send_key(scan_code(a.key), false);
                pause_for(80, generation);
                send_key(scan_code(a.key), true);
            }
            break;
        case Action::Kind::Hold:
            if (allowed()) {
                send_key(scan_code(a.key), false);
                g_held.insert(a.key);
            }
            break;
        case Action::Kind::Release:
            send_key(scan_code(a.key), true);
            g_held.erase(a.key);
            break;
        case Action::Kind::Mouse: {
            // The game ignores moves of one or two pixels (B4): never less than kMousePixels at a time, even if that
            // means fewer, farther apart moves.
            const int travel = (std::max)(std::abs(a.dx), std::abs(a.dy));
            const int steps = (std::max)(1, (std::min)(a.ms / 8, travel / kMousePixels));
            const int gap = (std::max)(8, a.ms / steps);
            for (int i = 0; i < steps; ++i) {
                if (!allowed() || g_generation.load() != generation) {
                    break;
                }
                send_mouse(a.dx * (i + 1) / steps - a.dx * i / steps, a.dy * (i + 1) / steps - a.dy * i / steps);
                if (!pause_for(gap, generation)) {
                    break;
                }
            }
            break;
        }
    }
}

void action_thread() {
    unsigned long long seen = g_generation.load();
    while (true) {
        Action a;
        unsigned long long generation = 0;
        {
            std::unique_lock lock(g_mutex);
            g_playing = false;
            g_changed.wait(lock, [&] { return g_stop || !g_queue.empty() || g_generation.load() != seen; });
            if (g_stop) {
                break;
            }
            if (g_generation.load() != seen) {  // cancelled while idle: let go of held keys
                seen = g_generation.load();
                lock.unlock();
                release_held();
                continue;
            }
            a = g_queue.front();
            g_queue.pop_front();
            g_playing = true;
            generation = g_generation.load();
        }
        if (g_user_input.load() || g_focus_lost.load()) {
            continue;  // drop: the controller is stopping
        }
        play(a, generation);
        if (g_generation.load() != generation) {
            release_held();
            seen = g_generation.load();
        }
    }
    release_held();
    const std::lock_guard lock(g_mutex);
    g_playing = false;
}

// During a run the player's keyboard and mouse are kept from the game (SPEC_BENCH.md § 6.4): while the game is in
// front, every physical key and mouse event is swallowed here, so it reaches neither the game nor any other window.
// Only Esc acts: it stops the run. Injected input (ours with the marker, or other software's) goes through.
// Ctrl+Alt+Del cannot be caught, and Windows skips a hook that stops answering, so the machine is never locked.
bool physical(ULONG_PTR extra, bool injected) { return extra != kMarker && !injected; }

LRESULT CALLBACK keyboard_hook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
        if (physical(k->dwExtraInfo, (k->flags & LLKHF_INJECTED) != 0)) {
            const bool down = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;
            if (down && k->vkCode == VK_ESCAPE) {
                note_user_input("Esc");
            }
            // The game must not see Esc either (its pause menu), nor any other key while it is in front.
            if (game_in_front() && (!g_player_plays.load() || k->vkCode == VK_ESCAPE)) {
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK mouse_hook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
        if (physical(m->dwExtraInfo, (m->flags & LLMHF_INJECTED) != 0) && !g_player_plays.load() && game_in_front()) {
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

// The pad as read from inside the game cannot be trusted to mean "the player took over" (B4: runs stopped at once by a
// pad lying still when read from outside). Only Start held for a moment stops a run; Esc does too (keyboard hook).
constexpr int kStartPolls = 7;  // of 100 ms

void watch_thread() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&keyboard_hook), &self);
    HHOOK keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, self, 0);
    HHOOK mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, self, 0);
    if (!keyboard || !mouse) {
        diag::log("bench: input hooks not installed (error %lu): player input is not watched", GetLastError());
    }
    HMODULE xinput = LoadLibraryW(L"xinput1_4.dll");
    auto get_state = xinput ? reinterpret_cast<XInputGetStateFn>(GetProcAddress(xinput, "XInputGetState")) : nullptr;
    int start_held[XUSER_MAX_COUNT] = {};
    bool told = false;  // what the pad sends is written to the log once, for the next diagnosis
    MSG msg;
    while (true) {
        const DWORD r = MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                quit = true;
            }
        }
        if (quit) {
            break;
        }
        if (r == WAIT_TIMEOUT && get_state) {
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
                XINPUT_STATE s{};
                if (get_state(i, &s) != ERROR_SUCCESS) {
                    start_held[i] = 0;
                    continue;
                }
                const XINPUT_GAMEPAD& g = s.Gamepad;
                if (!told && (g.wButtons || g.bLeftTrigger > 80 || g.bRightTrigger > 80 || std::abs(g.sThumbLX) > 16000 ||
                              std::abs(g.sThumbLY) > 16000 || std::abs(g.sThumbRX) > 16000 ||
                              std::abs(g.sThumbRY) > 16000)) {
                    told = true;
                    diag::log("bench: pad %lu reports buttons 0x%04x, triggers %u %u, sticks %d %d %d %d", i, g.wButtons,
                              g.bLeftTrigger, g.bRightTrigger, g.sThumbLX, g.sThumbLY, g.sThumbRX, g.sThumbRY);
                }
                start_held[i] = (g.wButtons & XINPUT_GAMEPAD_START) ? start_held[i] + 1 : 0;
                if (start_held[i] == kStartPolls) {
                    note_user_input("gamepad Start held");
                }
            }
        }
    }
    if (keyboard) UnhookWindowsHookEx(keyboard);
    if (mouse) UnhookWindowsHookEx(mouse);
    if (xinput) FreeLibrary(xinput);
}

}  // namespace

void set_window(HWND window) { g_window = window; }

bool start() {
    if (g_running.load()) {
        return true;
    }
    g_user_input = false;
    g_player_plays = false;
    g_focus_lost = false;
    {
        const std::lock_guard lock(g_what_mutex);
        g_what.clear();
    }
    {
        const std::lock_guard lock(g_mutex);
        g_stop = false;
        g_queue.clear();
    }
    input_block::guard(true);
    g_actions = std::thread(action_thread);
    g_watch = std::thread([] {
        g_watch_id = GetCurrentThreadId();
        watch_thread();
    });
    g_running = true;
    return true;
}

void stop() {
    if (!g_running.exchange(false)) {
        return;
    }
    {
        const std::lock_guard lock(g_mutex);
        g_stop = true;
        g_queue.clear();
        ++g_generation;
    }
    g_changed.notify_all();
    if (g_actions.joinable()) g_actions.join();
    for (int i = 0; i < 50 && g_watch_id.load() == 0; ++i) {
        Sleep(10);
    }
    PostThreadMessageW(g_watch_id.load(), WM_QUIT, 0, 0);
    if (g_watch.joinable()) g_watch.join();
    g_watch_id = 0;
    input_block::guard(false);
}

bool running() { return g_running.load(); }

void queue(const std::vector<Action>& actions) {
    {
        const std::lock_guard lock(g_mutex);
        for (const Action& a : actions) {
            g_queue.push_back(a);
        }
    }
    g_changed.notify_all();
}

bool busy() {
    const std::lock_guard lock(g_mutex);
    return g_playing || !g_queue.empty();
}

void cancel() {
    {
        const std::lock_guard lock(g_mutex);
        g_queue.clear();
        ++g_generation;
    }
    g_changed.notify_all();
}

void send(const Action& a) {
    if (a.kind == Action::Kind::Release) {
        send_key(scan_code(a.key), true);
    } else if (a.kind == Action::Kind::Hold && allowed()) {
        send_key(scan_code(a.key), false);
    }
}

void turn(int dx) {
    if (dx && allowed()) {
        send_mouse(dx, 0);
    }
}

bool foreground() { return game_in_front(); }

void let_the_player_play() {
    g_player_plays = true;
    input_block::guard(false);
}

bool user_input(std::string* what) {
    if (!g_user_input.load()) {
        return false;
    }
    if (what) {
        const std::lock_guard lock(g_what_mutex);
        *what = g_what;
    }
    return true;
}

bool focus_lost() { return g_focus_lost.load(); }

}  // namespace bench::driver
