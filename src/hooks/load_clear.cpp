#include "hooks/load_clear.h"

#include <windows.h>
#include <intrin.h>

#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "diag/file_watch.h"
#include "diag/log.h"
#include "hooks/patch.h"

namespace hooks::load_clear {
namespace {

using Memset = void*(__cdecl*)(void*, int, size_t);

constexpr size_t kLeast = 1 << 20;
constexpr size_t kPage = 4096;
constexpr size_t kStackSlots = 512;  // looked at above the call (4 KB): NAMS's allocator, then the game's
constexpr uint64_t kMark = 0x9D3C5A17E26B84F1ull;

// The loader's record (game.bin+0x19ad20): offsets taken from the instructions matched below.
constexpr size_t kState = 0x28, kBlock = 0x80, kSize = 0x88;
constexpr uint32_t kAllocating = 1, kAsking = 2, kReading = 3, kDone = 8;
struct Record {
    uint32_t state = 0;
    uint64_t block = 0, size = 0;
};

// mov [rbx+88h], rax (the size) ; test ; je ; ... ; call allocate ; mov [rbx+80h], rax ; test ; je ;
// and [rbx+98h], ~4 ; mov [rbx+28h], 2. "??": relative addresses.
constexpr int kAny = -1;
constexpr int kLoader[] = {
    0x48, 0x89, 0x83, 0x88, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x0F, 0x84, kAny, kAny, kAny, kAny, 0x44, 0x8B,
    0x8B, 0x98, 0x00, 0x00, 0x00, 0x45, 0x33, 0xC0, 0x48, 0x8B, 0x8B, 0x90, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xD0,
    0x41, 0xC1, 0xE9, 0x05, 0x41, 0x83, 0xE1, 0x01, 0xE8, kAny, kAny, kAny, kAny, 0x48, 0x89, 0x83, 0x80, 0x00,
    0x00, 0x00, 0x48, 0x85, 0xC0, 0x0F, 0x84, kAny, kAny, kAny, kAny, 0x83, 0xA3, 0x98, 0x00, 0x00, 0x00, 0xFB,
    0xC7, 0x43, 0x28, 0x02, 0x00, 0x00, 0x00};
constexpr size_t kReturnAt = 49;  // after the call

std::atomic<Mode> g_mode{Mode::Off};
std::atomic<Memset> g_memset{&std::memset};
uintptr_t g_return = 0;  // where the allocation returns in the loader; 0: not found

struct Pending {
    const unsigned char* record;
    unsigned char* block;
    size_t size;
};
std::mutex g_mutex;  // what follows
std::vector<Pending> g_pending;
Counts g_counts;

// No exception when the address is wrong (NAMS watches exceptions): Windows answers false.
bool read_record(const void* at, Record& out) {
    std::array<unsigned char, kSize + 8> bytes;
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), at, bytes.data(), bytes.size(), &got) || got != bytes.size()) return false;
    std::memcpy(&out.state, bytes.data() + kState, 4);
    std::memcpy(&out.block, bytes.data() + kBlock, 8);
    std::memcpy(&out.size, bytes.data() + kSize, 8);
    return true;
}

// The loader's record when this allocation is the one it waits for. `stack`: our return address and what is above. The
// loader keeps its record in rbx; a function between it and us has saved that register below the loader's return address.
const unsigned char* loader_record(const uintptr_t* stack, size_t size) {
    const auto* const end = reinterpret_cast<const uintptr_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    size_t at = 0;
    while (at < kStackSlots && stack + at < end && stack[at] != g_return) ++at;
    if (at == kStackSlots || stack + at >= end) return nullptr;
    for (size_t i = at; i-- > 0;) {
        const uintptr_t value = stack[i];
        if (value < 0x10000 || value % 8 != 0 || value >> 47 != 0) continue;
        Record record;
        if (read_record(reinterpret_cast<const void*>(value), record) && record.state == kAllocating && record.size == size) {
            return reinterpret_cast<const unsigned char*>(value);
        }
    }
    return nullptr;
}

double now_ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

// One mark at the end of each page, and one at the very end. Depends on the address, so that no file can hold it.
template <typename Action>
void each_mark(unsigned char* block, size_t size, Action action) {
    for (size_t end = kPage; end <= size; end += kPage) action(block + end - 8);
    if (size % kPage != 0) action(block + size - 8);
}
uint64_t mark_at(const unsigned char* at) { return kMark ^ reinterpret_cast<uintptr_t>(at) * 0x9E3779B97F4A7C15ull; }

constexpr int kNothing = -1, kOff = 0, kOn = 1, kCheck = 2, kMenu = 3;
int read_command() {
    static const std::wstring path = diag::directory() + L"nier_fsr_bench\\loadclear.txt";
    static unsigned frames = 0;
    if (++frames % 30 != 0 || !diag::file_watch::exists(path)) return kNothing;
    std::string word;
    {
        std::ifstream file(path);
        file >> word;
    }
    if (!DeleteFileW(path.c_str())) return kNothing;  // already taken: the watch answers a little late
    return word == "check" ? kCheck : word == "on" ? kOn : word == "off" ? kOff : word == "menu" ? kMenu : kNothing;
}

bool find_in_game() {
    const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(L"game.bin"));
    if (!base) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (std::memcmp(section->Name, ".text\0\0", 8) == 0) {
            return find_loader(base + section->VirtualAddress, section->Misc.VirtualSize);
        }
    }
    return false;
}

const char* name(Mode mode) { return mode == Mode::On ? "on" : mode == Mode::Check ? "check" : "off"; }

}  // namespace

bool find_loader(const unsigned char* start, size_t size) {
    constexpr size_t kLength = std::size(kLoader);
    const unsigned char* found = nullptr;
    unsigned places = 0;
    for (size_t at = 0; at + kLength <= size; ++at) {
        if (start[at] != 0x48 || start[at + 3] != 0x88) continue;
        size_t i = 0;
        while (i < kLength && (kLoader[i] == kAny || kLoader[i] == start[at + i])) ++i;
        if (i < kLength) continue;
        found = start + at;
        ++places;
    }
    g_return = places == 1 ? reinterpret_cast<uintptr_t>(found) + kReturnAt : 0;
    return places == 1;
}

Mode mode() { return g_mode.load(std::memory_order_relaxed); }

void set_mode(Mode mode) {
    const std::lock_guard lock(g_mutex);
    g_pending.clear();
    g_mode = g_return ? mode : Mode::Off;
}

__declspec(noinline) void* clear(void* block, int value, size_t size) {
    const Memset original = g_memset.load(std::memory_order_relaxed);
    if (size < kLeast || value != 0) return original(block, value, size);
    const Mode mode = g_mode.load(std::memory_order_relaxed);
    if (mode == Mode::Off) return original(block, value, size);
    const unsigned char* record = loader_record(static_cast<const uintptr_t*>(_AddressOfReturnAddress()), size);
    if (record && mode == Mode::On) {
        const std::lock_guard lock(g_mutex);
        ++g_counts.seen;
        g_counts.bytes += size;
        return block;
    }
    const double before = now_ms();
    original(block, value, size);
    const double spent = now_ms() - before;
    if (record) each_mark(static_cast<unsigned char*>(block), size, [](unsigned char* at) {
        const uint64_t mark = mark_at(at);
        std::memcpy(at, &mark, 8);
    });
    const std::lock_guard lock(g_mutex);
    if (record) {
        ++g_counts.seen;
        g_counts.bytes += size;
        g_counts.ms += spent;
        g_pending.push_back({record, static_cast<unsigned char*>(block), size});
    } else {
        ++g_counts.others;
        g_counts.other_bytes += size;
    }
    return block;
}

void verify() {
    const std::lock_guard lock(g_mutex);
    std::erase_if(g_pending, [](const Pending& p) {
        Record now;
        if (!read_record(p.record, now) || now.size != p.size || (now.block != reinterpret_cast<uintptr_t>(p.block) &&
                                                                 now.state != kAllocating)) {
            ++g_counts.lost;
            return true;
        }
        if (now.state == kAllocating || now.state == kAsking || now.state == kReading) return false;
        if (now.state != kDone) {
            ++g_counts.lost;
            return true;
        }
        size_t left = 0, first = 0;
        each_mark(p.block, p.size, [&](const unsigned char* at) {
            uint64_t value;
            std::memcpy(&value, at, 8);
            if (value != mark_at(at)) return;
            if (left++ == 0) first = static_cast<size_t>(at - p.block);
        });
        if (left == 0) {
            ++g_counts.verified;
            return true;
        }
        ++g_counts.wrong;
        diag::log("load clearing: ERROR, %zu marks left in a block of %zu bytes, first at %zu", left, p.size, first);
        return true;
    });
}

Counts take() {
    const std::lock_guard lock(g_mutex);
    return std::exchange(g_counts, {});
}

void update(bool setting) {
    static bool patched = false, refused = false;
    static unsigned frames = 0;
    static Counts total;
    static int order = kMenu;
    static Mode applied = Mode::Off;
    const int asked = read_command();
    if (asked != kNothing) order = asked;
    Mode wanted = order == kCheck ? Mode::Check : order == kOn || (order == kMenu && setting) ? Mode::On : Mode::Off;
    if (refused) wanted = Mode::Off;
    // The game is loaded after us: wait for it.
    if (wanted != applied && (wanted == Mode::Off || GetModuleHandleW(L"game.bin"))) {
        if (wanted != Mode::Off && !g_return && !find_in_game()) {
            refused = true;
            wanted = Mode::Off;
            diag::log("load clearing: the game's file loader was not found in exactly one place, nothing is changed");
        }
        void* previous = nullptr;
        if (wanted != Mode::Off && !patched) {
            // g_memset already holds a memset that works if another thread calls us at once.
            patched = patch_import("VCRUNTIME140.dll", "memset", reinterpret_cast<void*>(&clear), &previous);
            if (patched) {
                g_memset = reinterpret_cast<Memset>(previous);
            } else {
                refused = true;
                wanted = Mode::Off;
                diag::log("load clearing: memset is not in the import table, nothing is changed");
            }
        }
        set_mode(wanted);
        if (wanted == Mode::Off && patched) {
            patched = !patch_import("VCRUNTIME140.dll", "memset", reinterpret_cast<void*>(g_memset.load()), &previous);
        }
        applied = wanted;
        if (asked == kNothing) diag::log("load clearing: now « %s »", name(mode()));
    }
    if (asked != kNothing) {
        constexpr const char* kWords[] = {"off", "on", "check", "menu"};
        diag::log("load clearing: asked « %s », now « %s »", kWords[asked], name(mode()));
    }
    if (mode() == Mode::Check) verify();
    if (mode() == Mode::Off && frames == 0) return;
    const Counts now = take();
    total.seen += now.seen;
    total.bytes += now.bytes;
    total.others += now.others;
    total.other_bytes += now.other_bytes;
    total.verified += now.verified;
    total.lost += now.lost;
    total.wrong += now.wrong;
    total.ms += now.ms;
    if (now.wrong) {
        refused = true;
        set_mode(Mode::Off);
        diag::log("load clearing: turned off until the next start");
    }
    if (++frames < 1500 && mode() != Mode::Off) return;
    frames = 0;
    if (total.seen || total.others) {
        diag::log("load clearing: %llu blocks of the file loader (%.0f MB, cleared in %.1f ms), %llu verified, %llu lost, "
                  "%llu wrong ; other large clearings %llu (%.0f MB)",
                  total.seen, static_cast<double>(total.bytes) / 1048576.0, total.ms, total.verified, total.lost, total.wrong,
                  total.others, static_cast<double>(total.other_bytes) / 1048576.0);
    }
    total = {};
}

}  // namespace hooks::load_clear
