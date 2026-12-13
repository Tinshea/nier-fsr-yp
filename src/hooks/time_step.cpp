#include "hooks/time_step.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <string>

#include "diag/file_watch.h"
#include "diag/log.h"

namespace hooks::time_step {
namespace {

// Build 4.0.1 of NAMS's game.bin. `hash`: FNV-1a of the whole function, as it is in memory.
struct Known {
    size_t at, size;
    uint64_t hash;
};
constexpr Known kAir{0x471960, 382, 0xcc0cffe47a7c8354ull};
constexpr Known kClock{0x14bea0, 323, 0x931417242bd70744ull};      // fills the clock below
constexpr Known kMainLoop{0x75ee10, 1075, 0x594b6f4ed253b59eull};
constexpr Known kPress{0x52b220, 145, 0x9fde531546a96a52ull};      // takes 1 off the counters of the remembered presses
constexpr size_t kPressMoved = 6;        // mov eax, [rcx+770h]
constexpr size_t kAirMoved = 7;          // mov rax, rsp ; mov [rax+18h], rbx
constexpr size_t kLoopCall = 0x75eed1;   // after NAMS has written the step, before the two jobs of the frame
constexpr size_t kStep = 0x102a310;      // frame length in 60ths of a second
constexpr size_t kFactor = 0x102a318, kLength = 0x102a31c;  // the step is normally their product
constexpr size_t kImposed = 0xf80404;    // above zero: the step is this one

// Read by the air control function in the player, and nothing else.
constexpr size_t kSpeedX = 0x1490, kSpeedZ = 0x1498, kPlayerBytes = 0x16f10;
constexpr size_t kRead[] = {0x94, 0x13d0, 0x1434, 0x143c, 0x16f0c};

std::atomic<bool> g_air{false}, g_mean{false}, g_press{false};
std::atomic<bool> g_press_tick{true};  // this frame counts for the remembered presses
AirControl g_air_original = nullptr;
using LoopCall = void* (*)(void*);
LoopCall g_loop_original = nullptr;
using PressCount = void (*)(unsigned char*);
PressCount g_press_original = nullptr;
unsigned char* g_game = nullptr;
bool g_installed = false;

StepMean g_steps;        // main thread
SixtyClock g_sixty;      // main thread
unsigned g_press_frames = 0, g_press_ticks = 0;  // main thread
float g_written = 0;     // main thread; 0: step left as it was
struct Counts {
    unsigned frames = 0, left = 0, replaced = 0;
    double jumps = 0, even_jumps = 0;  // squared relative change from one step to the next
    float last = 0, last_even = 0;
} g_counts;              // main thread
std::atomic<unsigned> g_air_calls{0}, g_air_left{0}, g_press_calls{0}, g_press_held{0};

float read(const unsigned char* at) {
    float value;
    std::memcpy(&value, at, 4);
    return value;
}
void write(unsigned char* at, float value) { std::memcpy(at, &value, 4); }

uint64_t fnv(const unsigned char* at, size_t size) {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ at[i]) * 0x100000001b3ull;
    return hash;
}

// Readable, whole: the functions are compared without risk if game.bin is another file.
bool same(const unsigned char* game, const Known& known) {
    MEMORY_BASIC_INFORMATION info{};
    const unsigned char* const at = game + known.at;
    if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        static_cast<const unsigned char*>(info.BaseAddress) + info.RegionSize < at + known.size) {
        return false;
    }
    return fnv(at, known.size) == known.hash;
}

void air(unsigned char* player, float speed, int along_facing, int fast_blend) {
    if (g_air.load(std::memory_order_relaxed)) {
        if (steer(g_air_original, player, speed, along_facing, fast_blend, read(g_game + kStep))) {
            ++g_air_calls;
            return;
        }
        ++g_air_left;
    }
    g_air_original(player, speed, along_facing, fast_blend);
}

void press(unsigned char* buttons) {
    if (g_press.load(std::memory_order_relaxed)) {
        ++g_press_calls;
        if (!g_press_tick.load(std::memory_order_relaxed)) {
            ++g_press_held;
            return;
        }
    }
    g_press_original(buttons);
}

void even_step() {
    const float step = read(g_game + kStep);
    const float plain = read(g_game + kFactor) * read(g_game + kLength);
    ++g_counts.frames;
    if (read(g_game + kImposed) > 0 || !(step > 0) || !(std::fabs(step - plain) <= 0.002f * step)) {
        g_steps.reset();
        g_written = 0;
        g_counts.last = 0;
        ++g_counts.left;
        return;
    }
    const float even = g_steps.next(step);
    write(g_game + kStep, even);
    g_written = even;
    if (g_counts.last > 0) {
        g_counts.jumps += std::pow((step - g_counts.last) / step, 2);
        g_counts.even_jumps += std::pow((even - g_counts.last_even) / step, 2);
    }
    g_counts.last = step;
    g_counts.last_even = even;
}

void* loop_call(void* argument) {
    if (g_mean.load(std::memory_order_relaxed)) even_step();
    if (g_press.load(std::memory_order_relaxed)) {
        const bool tick = g_sixty.next(read(g_game + kStep));
        g_press_tick.store(tick, std::memory_order_relaxed);
        ++g_press_frames;
        if (tick) ++g_press_ticks;
    }
    return g_loop_original(argument);
}

// 4 KB less than 2 GB away from `at`, for the jumps.
unsigned char* near_page(const unsigned char* at) {
    constexpr uintptr_t kGrain = 0x10000, kReach = 0x70000000;
    const uintptr_t middle = reinterpret_cast<uintptr_t>(at) & ~(kGrain - 1);
    for (uintptr_t away = kGrain; away < kReach; away += kGrain) {
        for (const uintptr_t wanted : {middle - away, middle + away}) {
            MEMORY_BASIC_INFORMATION info{};
            if (wanted < kGrain || !VirtualQuery(reinterpret_cast<void*>(wanted), &info, sizeof(info)) ||
                info.State != MEM_FREE) {
                continue;
            }
            if (void* page = VirtualAlloc(reinterpret_cast<void*>(wanted), 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) {
                return static_cast<unsigned char*>(page);
            }
        }
    }
    return nullptr;
}

// mov r11, target ; jmp r11. r11 belongs to nobody at the entry of a function.
size_t far_jump(unsigned char* out, const void* target) {
    const unsigned char code[] = {0x49, 0xBB, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0xFF, 0xE3};
    std::memcpy(out, code, sizeof(code));
    std::memcpy(out + 2, &target, 8);
    return sizeof(code);
}

enum Order { kOff, kOn, kMenu };
struct Orders {
    Order air = kMenu, step = kMenu, press = kMenu;
};
bool read_command(Orders& orders) {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\timestep.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return false;
    std::string which, word;
    Orders asked = orders;
    {
        std::ifstream file(path);
        while (file >> which >> word) {
            const Order order = word == "on" ? kOn : word == "off" ? kOff : kMenu;
            if (which == "air") asked.air = order;
            if (which == "step") asked.step = order;
            if (which == "press") asked.press = order;
        }
    }
    if (!DeleteFileW(path.c_str())) return false;  // already taken: the watch answers a little late
    orders = asked;
    return true;
}

}  // namespace

float StepMean::next(float step) {
    float mean = 0;
    for (unsigned i = 0; i < count_; ++i) mean += last_[i];
    if (count_) mean /= static_cast<float>(count_);
    if (count_ >= 4 && (step > 1.5f * mean || step < 0.5f * mean)) {
        if (++strange_ < 4) return step;  // a hitch: its true length
        count_ = at_ = 0;                 // the frame rate has changed
    }
    strange_ = 0;
    last_[at_] = step;
    at_ = (at_ + 1) % kFrames;
    if (count_ < kFrames) ++count_;
    mean = 0;
    for (unsigned i = 0; i < count_; ++i) mean += last_[i];
    mean /= static_cast<float>(count_);
    owed_ += static_cast<double>(step) - mean;
    const double most = 0.02 * mean;
    const double back = std::fmin(std::fmax(0.05 * owed_, -most), most);
    owed_ -= back;
    return static_cast<float>(mean + back);
}

bool SixtyClock::next(float step) {
    if (!(step > 0 && step < 0.999f)) {
        waiting_ = 0;
        return true;
    }
    waiting_ += step;
    if (waiting_ < 1) return false;
    waiting_ -= 1;
    return true;
}

bool steer(AirControl original, unsigned char* player, float speed, int along_facing, int fast_blend, float step) {
    if (!(step > 0 && step < 0.999f)) return false;
    // The function writes new = share * old + part. Run on a copy with an old speed of 0, then 1, it gives both, whatever the
    // branch it takes. One copy: the player is moved by one thread; a second one would get the game's function.
    alignas(16) static unsigned char copy[kPlayerBytes];
    static std::atomic_flag busy;
    if (busy.test_and_set(std::memory_order_acquire)) return false;
    for (const size_t at : kRead) std::memcpy(copy + at, player + at, 4);
    float out[2][2];
    for (int old = 0; old < 2; ++old) {
        write(copy + kSpeedX, static_cast<float>(old));
        write(copy + kSpeedZ, static_cast<float>(old));
        original(copy, speed, along_facing, fast_blend);
        out[old][0] = read(copy + kSpeedX);
        out[old][1] = read(copy + kSpeedZ);
    }
    busy.clear(std::memory_order_release);
    const float share = out[1][0] - out[0][0];
    if (!(share > 0.01f && share < 0.999f) || !(std::fabs(out[1][1] - out[0][1] - share) < 0.001f)) return false;
    const float kept = std::pow(share, step);
    const float part = (1 - kept) / (1 - share);
    write(player + kSpeedX, kept * read(player + kSpeedX) + part * out[0][0]);
    write(player + kSpeedZ, kept * read(player + kSpeedZ) + part * out[0][1]);
    return true;
}

bool redirect(unsigned char* at, bool call, size_t moved, void* detour, void** original) {
    const auto address = reinterpret_cast<uintptr_t>(at);
    if (address % 8 > 3 || (call ? *at != 0xE8 : moved < 5 || moved > 32)) return false;
    unsigned char* const page = near_page(at);
    if (!page) return false;
    size_t used = far_jump(page, detour);
    if (call) {
        int32_t away;
        std::memcpy(&away, at + 1, 4);
        *original = at + 5 + away;
    } else {
        used = 32;
        *original = page + used;
        std::memcpy(page + used, at, moved);
        far_jump(page + used + moved, at + moved);
    }
    DWORD before = 0, ignored = 0;
    if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &before) ||
        !VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &before)) {
        VirtualFree(page, 0, MEM_RELEASE);
        return false;
    }
    unsigned char bytes[8];
    auto* const whole = reinterpret_cast<volatile LONG64*>(address & ~uintptr_t{7});
    std::memcpy(bytes, const_cast<const LONG64*>(whole), 8);
    const auto away = static_cast<int32_t>(page - (at + 5));
    bytes[address % 8] = call ? 0xE8 : 0xE9;
    std::memcpy(bytes + address % 8 + 1, &away, 4);
    LONG64 value;
    std::memcpy(&value, bytes, 8);
    InterlockedExchange64(whole, value);
    VirtualProtect(at, 5, before, &ignored);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    return true;
}

bool install(unsigned char* game) {
    if (g_installed) return true;
    if (!game || !same(game, kAir) || !same(game, kClock) || !same(game, kMainLoop) || !same(game, kPress)) {
        return false;
    }
    g_game = game;
    g_installed = redirect(game + kAir.at, false, kAirMoved, reinterpret_cast<void*>(&air),
                           reinterpret_cast<void**>(&g_air_original)) &&
                  redirect(game + kLoopCall, true, 0, reinterpret_cast<void*>(&loop_call),
                           reinterpret_cast<void**>(&g_loop_original)) &&
                  redirect(game + kPress.at, false, kPressMoved, reinterpret_cast<void*>(&press),
                           reinterpret_cast<void**>(&g_press_original));
    return g_installed;
}

void set_on(bool air_on, bool step_on, bool press_on) {
    g_air = air_on;
    g_mean = step_on;
    g_press = press_on;
}

void update(bool air_setting, bool step_setting, bool press_setting) {
    static Orders orders;
    static bool refused = false;
    static unsigned frames = 0;
    const bool asked = read_command(orders);
    const bool air_on = !refused && (orders.air == kOn || (orders.air == kMenu && air_setting));
    const bool step_on = !refused && (orders.step == kOn || (orders.step == kMenu && step_setting));
    const bool press_on = !refused && (orders.press == kOn || (orders.press == kMenu && press_setting));
    const bool any = air_on || step_on || press_on;
    auto* const game = reinterpret_cast<unsigned char*>(GetModuleHandleW(L"game.bin"));
    if ((air_on != g_air || step_on != g_mean || press_on != g_press) && (game || !any)) {  // the game is loaded after us
        if (any && !install(game)) {
            refused = true;
            set_on(false, false, false);
            diag::log("time step: game.bin is not the known build or could not be changed, the three options stay off");
        } else {
            if (step_on != g_mean) {
                g_steps.reset();
                g_written = 0;
            }
            set_on(air_on, step_on, press_on);
            diag::log("time step: 60 FPS jump control %s, even motion steps %s, 60 FPS button memory %s", air_on ? "on" : "off",
                      step_on ? "on" : "off", press_on ? "on" : "off");
        }
        frames = 0;
        g_counts = {};
        g_press_frames = g_press_ticks = 0;
        g_press_calls = g_press_held = 0;
    } else if (asked) {
        diag::log("time step: command read, jump control %s, even steps %s, button memory %s", air_on ? "on" : "off",
                  step_on ? "on" : "off", press_on ? "on" : "off");
    }
    if (!g_installed) return;
    // Our step must still be there at the end of the frame: otherwise someone writes it after us.
    if (g_mean && g_written > 0 && read(g_game + kStep) != g_written) ++g_counts.replaced;
    if (++frames < 1500) return;
    frames = 0;
    if (const unsigned calls = g_air_calls.exchange(0), left = g_air_left.exchange(0); calls || left) {
        diag::log("time step: in 1500 frames, %u air controls corrected, %u left to the game", calls, left);
    }
    if (const unsigned even = g_counts.frames - g_counts.left; g_counts.frames) {
        diag::log("time step: %u frames evened, %u left, %u written over by another; change from one step to the next %.1f %% -> "
                  "%.1f %%, owed %.2f",
                  even, g_counts.left, g_counts.replaced, even ? 100 * std::sqrt(g_counts.jumps / even) : 0.0,
                  even ? 100 * std::sqrt(g_counts.even_jumps / even) : 0.0, g_steps.owed());
    }
    g_counts = {};
    // One player asks once a frame: calls close to 1500, a multiple with several players.
    if (g_press_frames) {
        diag::log("time step: button memory, %u frames, %u of them counted as a 60th, %u countdowns asked, %u held back", g_press_frames,
                  g_press_ticks, g_press_calls.exchange(0), g_press_held.exchange(0));
    }
    g_press_frames = g_press_ticks = 0;
}

}  // namespace hooks::time_step
