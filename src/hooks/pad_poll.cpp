#include "hooks/pad_poll.h"

#include <atomic>
#include <fstream>
#include <string>

#include "diag/file_watch.h"
#include "diag/log.h"
#include "hooks/patch.h"

namespace hooks::pad_poll {
namespace {

using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

uint64_t system_clock() { return GetTickCount64(); }

std::atomic<bool> g_on{false};
std::atomic<GetState> g_original{nullptr};
std::atomic<uint64_t (*)()> g_clock{&system_clock};
bool g_installed = false;  // Present thread

// The game calls from one thread; atomics only so that another one could not read half a value.
struct Slot {
    std::atomic<bool> seen{false};
    std::atomic<uint64_t> last_seen{0};
    std::atomic<uint64_t> again{0};  // an empty slot: not asked before this time; 0: ask
};
Slot g_slots[XUSER_MAX_COUNT];

std::atomic<uint64_t> g_calls{0}, g_skipped{0}, g_empty{0}, g_empty_ticks{0};

DWORD WINAPI get_state(DWORD user, XINPUT_STATE* state) {
    const GetState original = g_original.load();
    if (user >= XUSER_MAX_COUNT) return original(user, state);
    ++g_calls;
    Slot& slot = g_slots[user];
    const uint64_t now = g_clock.load()();
    const uint64_t again = slot.again.load();
    if (g_on && again != 0 && now < again) {
        ++g_skipped;
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    LARGE_INTEGER before, after;
    QueryPerformanceCounter(&before);
    const DWORD result = original(user, state);
    QueryPerformanceCounter(&after);
    if (result == ERROR_DEVICE_NOT_CONNECTED) {
        ++g_empty;
        g_empty_ticks += static_cast<uint64_t>(after.QuadPart - before.QuadPart);
        if (!slot.seen || now - slot.last_seen >= kGraceMs) {
            // The first time, each slot waits a different time: so that the four searches do not fall in one frame.
            slot.again = now + (again == 0 ? kAgainMs * (user + 1) / XUSER_MAX_COUNT : kAgainMs);
        }
        return result;
    }
    if (result == ERROR_SUCCESS) {
        slot.last_seen = now;
        slot.seen = true;
    }
    slot.again = 0;
    return result;
}

constexpr int kNothing = -1, kOff = 0, kOn = 1, kMenu = 2;
int read_command() {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\padpoll.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return kNothing;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return kNothing;  // already taken: the watch answers a little late
    return word == "on" ? kOn : word == "off" ? kOff : word == "menu" ? kMenu : kNothing;
}

}  // namespace

bool install(void* module) {
    if (g_installed) return true;
    // Known before the pointer is changed, should another thread call at once.
    const HMODULE library = GetModuleHandleW(L"XINPUT1_4.dll");
    g_original = library ? reinterpret_cast<GetState>(GetProcAddress(library, MAKEINTRESOURCEA(2))) : nullptr;
    void* previous = nullptr;
    if (!g_original || !patch_module_import(module, "XINPUT1_4.dll", MAKEINTRESOURCEA(2),
                                            reinterpret_cast<void*>(&get_state), &previous)) {
        return false;
    }
    g_original = reinterpret_cast<GetState>(previous);
    g_installed = true;
    return true;
}

void set_on(bool on) { g_on = on; }
void set_clock(uint64_t (*clock)()) { g_clock = clock; }

Counts take() {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    Counts out;
    out.calls = g_calls.exchange(0);
    out.skipped = g_skipped.exchange(0);
    out.empty = g_empty.exchange(0);
    out.empty_ms = static_cast<double>(g_empty_ticks.exchange(0)) * 1000.0 / static_cast<double>(frequency.QuadPart);
    return out;
}

void update(bool setting) {
    static int order = kMenu;
    static bool refused = false;
    static unsigned frames = 0;
    const int asked = read_command();
    if (asked != kNothing) order = asked;
    const bool wanted = !refused && (order == kOn || (order == kMenu && setting));
    // The game is loaded after us: wait for it.
    if (wanted != g_on && (!wanted || GetModuleHandleW(L"game.bin"))) {
        if (wanted && !install(GetModuleHandleW(L"game.bin"))) {
            refused = true;
            diag::log("controllers: XInputGetState is not in the game's import table, nothing is changed");
        } else {
            set_on(wanted);
            diag::log("controllers: empty slots %s", wanted ? "asked once a second" : "asked every time");
        }
    }
    if (asked != kNothing) {
        constexpr const char* kWords[] = {"off", "on", "menu"};
        diag::log("controllers: asked « %s », now « %s »", kWords[asked], g_on ? "on" : "off");
        take();  // the next report starts here
        frames = 0;
    }
    if (++frames < 1500) return;
    frames = 0;
    if (const Counts now = take(); now.calls) {
        diag::log("controllers: in 1500 frames, %llu calls, %llu answered at once, %llu empty slots asked to Windows (%.2f ms)",
                  now.calls, now.skipped, now.empty, now.empty_ms);
    }
}

}  // namespace hooks::pad_poll
