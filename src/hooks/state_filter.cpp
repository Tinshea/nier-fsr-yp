#include "hooks/state_filter.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <string>

#include "diag/file_watch.h"
#include "diag/log.h"
#include "hooks/time_step.h"

namespace hooks::state_filter {
namespace {

// NAMS.exe 4.0.1. `hash`: FNV-1a of the bytes, as they are in memory.
struct Known {
    size_t at, size;
    uint64_t hash;
};
constexpr Known kKnown[] = {
    {0x2b8d77, 183, 0xefe4883e9b1a7b3eull},   // puts a command in the queue
    {0x3089d8, 1826, 0xa56fe6d40a923f00ull},  // reads a batch
    {0x7edf18, 80, 0x4dd4683454bbc0aeull},    // which code for which kind
    {0x30a9dc, 686, 0xaab72e6649885737ull},   // sets the vertex format
};
constexpr size_t kPush = 0x2b8daa;        // lock held: mov rdi, [length of the batch], 7 bytes
constexpr size_t kPushGoesOn = 0x2b8db1, kPushEnds = 0x2b8e20;  // the latter releases the lock
constexpr size_t kLength = 0x80a778;
constexpr size_t kRead = 0x3090d8;        // one command done: jne to the next, 6 bytes; r15 = next command, r14 = end
constexpr size_t kReadNext = 0x308a07, kReadEnds = 0x3090de;
constexpr size_t kFormat = 0x80d370, kIndex = 0x80d940, kVertexShader = 0x80d350, kPixelShader = 0x80d360;

std::atomic<Mode> g_mode{Mode::off};
std::atomic<bool> g_wrong{false};
const unsigned char* g_nams = nullptr;
bool g_installed = false;

// One writer each: the pushing side under NAMS's lock, the reading side in its only thread.
Held g_pushed, g_done;
std::atomic<uint64_t> g_pushes{0}, g_skips{0}, g_compared{0}, g_different{0};

void add(std::atomic<uint64_t>& counter, uint64_t amount) {
    counter.store(counter.load(std::memory_order_relaxed) + amount, std::memory_order_relaxed);
}

bool same(const unsigned char* nams, const Known& known) {
    MEMORY_BASIC_INFORMATION info{};
    const unsigned char* const at = nams + known.at;
    if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        static_cast<const unsigned char*>(info.BaseAddress) + info.RegionSize < at + known.size) {
        return false;
    }
    uint64_t hash = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < known.size; ++i) hash = (hash ^ at[i]) * 0x100000001b3ull;
    return hash == known.hash;
}

// In NAMS's push, its lock held. True: the command is not queued.
bool pushing(const Command* command, uint64_t length) noexcept {
    if (g_mode.load(std::memory_order_relaxed) != Mode::skip) {
        g_pushed.forget();
        return false;
    }
    if (length == 0) g_pushed.forget();
    const bool repeated = g_pushed.next(*command);
    add(g_pushes, 1);
    if (repeated) add(g_skips, 1);
    return repeated;
}

// In NAMS's reading thread, after each command. `batch`: its first command.
void done(const Command* command, const Command* batch) noexcept {
    if (g_mode.load(std::memory_order_relaxed) == Mode::off) {
        g_done.forget();
        return;
    }
    if (command == batch) g_done.forget();
    g_done.next(*command);
    add(g_compared, 1);
    if (differences(g_done, g_nams) == 0) return;
    add(g_different, 1);
    g_wrong.store(true, std::memory_order_relaxed);
    g_mode.store(Mode::off, std::memory_order_relaxed);
}

struct Code {
    unsigned char* at;
    void bytes(std::initializer_list<unsigned char> list) {
        for (const unsigned char byte : list) *at++ = byte;
    }
    void address(const void* value) {
        std::memcpy(at, &value, 8);
        at += 8;
    }
    void call(const void* function) {
        bytes({0x48, 0xB8});  // mov rax, function
        address(function);
        bytes({0xFF, 0xD0});  // call rax
    }
    void jump(const void* target) {  // 13 bytes
        bytes({0x49, 0xBB});  // mov r11, target
        address(target);
        bytes({0x41, 0xFF, 0xE3});  // jmp r11
    }
};

enum Order { kOn, kOff, kCheck, kMenu };
bool read_command(Order& order) {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\statefilter.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return false;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return false;  // already taken: the watch answers a little late
    order = word == "on" ? kOn : word == "off" ? kOff : word == "check" ? kCheck : kMenu;
    return true;
}

}  // namespace

bool Held::next(const Command& command) {
    int which = 0;
    switch (command.kind) {
        case 5: which = 0; break;
        case 7: which = 1; break;
        case 8: which = 2; break;
        case 9: which = 3; break;
        // Their code in NAMS never writes the four states.
        case 6: case 10: case 11: case 12: case 18: case 20: return false;
        default: forget(); return false;
    }
    State& state = states_[which];
    const uint64_t place = which == 1 ? command.place : 0;
    if (state.known && state.set == command.set && state.value == command.value && state.place == place) return true;
    state = {true, command.set, command.value, place};
    any_ = true;
    return false;
}

void Held::forget() {
    if (!any_) return;
    for (State& state : states_) state.known = false;
    any_ = false;
}

int differences(const Held& held, const unsigned char* nams) {
    if (!held.any()) return 0;
    const auto differs = [nams](const Held::State& state, size_t at, bool index) {
        if (!state.known) return false;
        uint32_t set, offset;
        uint64_t value;
        std::memcpy(&set, nams + at, 4);
        std::memcpy(&value, nams + at + 8, 8);
        if ((set & 1) != (state.set & 1)) return true;
        if (!(set & 1)) return false;  // nothing set: NAMS does not look at the rest
        if (value != state.value) return true;
        if (!index) return false;
        std::memcpy(&offset, nams + at + 16, 4);
        return offset != static_cast<uint32_t>(state.place);
    };
    return differs(held.format(), kFormat, false) + differs(held.index(), kIndex, true) +
           differs(held.vertex_shader(), kVertexShader, false) + differs(held.pixel_shader(), kPixelShader, false);
}

bool install(unsigned char* nams) {
    if (g_installed) return true;
    if (!nams) return false;
    for (const Known& known : kKnown) {
        if (!same(nams, known)) return false;
    }
    auto* const page = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!page) return false;
    g_nams = nams;
    // Both places are between two calls of NAMS's code: rax, rcx, rdx, r8 to r11 are free, the stack is aligned and has the room
    // a call needs.
    Code push{page};
    push.bytes({0x48, 0xB8});  // mov rax, &length
    push.address(nams + kLength);
    push.bytes({0x48, 0x8B, 0x38,    // mov rdi, [rax]
                0x48, 0x89, 0xF1,    // mov rcx, rsi
                0x48, 0x89, 0xFA});  // mov rdx, rdi
    push.call(reinterpret_cast<const void*>(&pushing));
    push.bytes({0x84, 0xC0, 0x75, 0x0D});  // test al, al ; jnz over the next jump
    push.jump(nams + kPushGoesOn);
    push.jump(nams + kPushEnds);
    Code read{page + 256};
    read.bytes({0x49, 0x8D, 0x4F, 0xC0,                              // lea rcx, [r15-40h]
                0x48, 0x8B, 0x94, 0x24, 0xA8, 0x00, 0x00, 0x00});  // mov rdx, [rsp+0A8h]
    read.call(reinterpret_cast<const void*>(&done));
    read.bytes({0x4D, 0x39, 0xF7, 0x74, 0x0D});  // cmp r15, r14 ; je over the next jump
    read.jump(nams + kReadNext);
    read.jump(nams + kReadEnds);
    DWORD before = 0;
    if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &before)) {
        VirtualFree(page, 0, MEM_RELEASE);
        return false;
    }
    // The comparison first: if the second jump cannot be put, nothing can be left out. The moved bytes are never run: the code above
    // does their work.
    void* unused = nullptr;
    g_installed = time_step::redirect(nams + kRead, false, 6, page + 256, &unused) &&
                  time_step::redirect(nams + kPush, false, 7, page, &unused);
    return g_installed;
}

void set_mode(Mode mode) {
    if (g_wrong.load(std::memory_order_relaxed)) mode = Mode::off;
    g_mode.store(mode, std::memory_order_relaxed);
    // Found wrong in between: the reading side's word is the last.
    if (g_wrong.load(std::memory_order_relaxed)) g_mode.store(Mode::off, std::memory_order_relaxed);
}

Counts counts() {
    return {g_pushes.load(std::memory_order_relaxed), g_skips.load(std::memory_order_relaxed),
            g_compared.load(std::memory_order_relaxed), g_different.load(std::memory_order_relaxed)};
}

void update(bool setting) {
    static Order order = kMenu;
    static bool refused = false, said_wrong = false;
    static unsigned frames = 0;
    static Mode shown = Mode::off;
    static Counts last{};
    const bool asked = read_command(order);
    if (g_wrong.load(std::memory_order_relaxed) && !said_wrong) {
        said_wrong = true;
        diag::log("repeated commands: NAMS's state is not the expected one after %llu commands, option off until the game restarts",
                  static_cast<unsigned long long>(counts().compared));
    }
    const bool wanted = order == kOn || (order == kMenu && setting);
    Mode mode = refused || said_wrong ? Mode::off : wanted ? Mode::skip : order == kCheck ? Mode::check : Mode::off;
    if (mode == Mode::skip && counts().compared < kProof) mode = Mode::check;
    if (mode != Mode::off && !install(reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr)))) {
        refused = true;
        mode = Mode::off;
        diag::log("repeated commands: NAMS.exe is not the known build or could not be changed, option off");
    }
    set_mode(mode);
    if (mode != shown || asked) {
        diag::log("repeated commands: %s", mode == Mode::skip ? "left out" : mode == Mode::check ? "compared only" : "off");
        shown = mode;
        frames = 0;
        last = counts();
    }
    if (mode == Mode::off || ++frames < 1500) return;
    const Counts now = counts();
    const uint64_t pushed = now.pushed - last.pushed;
    diag::log("repeated commands: in 1500 frames, %llu commands, %llu left out (%.1f %%), %llu compared, %llu different",
              static_cast<unsigned long long>(pushed), static_cast<unsigned long long>(now.skipped - last.skipped),
              pushed ? 100.0 * static_cast<double>(now.skipped - last.skipped) / static_cast<double>(pushed) : 0.0,
              static_cast<unsigned long long>(now.compared - last.compared), static_cast<unsigned long long>(now.different));
    frames = 0;
    last = now;
}

}  // namespace hooks::state_filter
