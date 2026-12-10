#include "bench/actors.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace bench::actors {
namespace {

constexpr uintptr_t kRegistry = 0x1029860;
constexpr size_t kSlot = 0x10;       // u32 handle, padding, record*
constexpr uintptr_t kCapacity = 0x1029850;  // u32: the number of slots (16 384)
constexpr size_t kSlice = 2048;             // slots looked at per call: the whole registry in 8 frames
constexpr size_t kObject = 0x48;     // in a record
constexpr size_t kPosition = 0x50;
constexpr size_t kHealth = 0x858;
constexpr uintptr_t kModuleSpan = 0x2000000;

bool copy(uintptr_t address, void* out, size_t size) {
    SIZE_T done = 0;
    return address > 0x10000 && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size,
                                                  &done) &&
           done == size;
}

// "Em0000" or "Pl0000": the RTTI type name without its decoration. False for anything else (parts, weapons...).
bool class_of(uintptr_t game, uintptr_t object, bool& enemy, bool* pl0000 = nullptr) {
    uintptr_t vtable = 0, locator = 0;
    uint32_t descriptor = 0;
    char name[16] = {};
    if (!copy(object, &vtable, sizeof vtable) || vtable < game || vtable >= game + kModuleSpan ||
        !copy(vtable - 8, &locator, sizeof locator) || !copy(locator + 0xc, &descriptor, sizeof descriptor) ||
        !copy(game + descriptor + 0x10, name, sizeof name - 1)) {
        return false;
    }
    // ".?AVEm0000@@"
    if (std::strncmp(name, ".?AV", 4) != 0 || std::strncmp(name + 10, "@@", 2) != 0) {
        return false;
    }
    enemy = std::strncmp(name + 4, "Em", 2) == 0;
    if (pl0000) {
        *pl0000 = std::strncmp(name + 4, "Pl0000", 6) == 0;
    }
    return enemy || std::strncmp(name + 4, "Pl", 2) == 0;
}

// The characters found so far. The registry is large (16 384 slots, B4: characters were around slot 6 000), so each
// call looks at one slice of it: reading it whole every time would cost frame time during a measured segment.
struct Known {
    size_t slot = 0;
    uintptr_t object = 0;
    bool enemy = false;
};
std::vector<Known> g_known;
size_t g_next_slot = 0;

void scan(uintptr_t game, uintptr_t table, size_t slots) {
    if (g_next_slot >= slots) {
        g_next_slot = 0;
    }
    const size_t first = g_next_slot;
    const size_t count = (std::min)(kSlice, slots - first);
    g_next_slot = first + count;
    std::vector<uint8_t> entries(kSlot * count);
    if (!copy(table + kSlot * first, entries.data(), entries.size())) {
        return;
    }
    std::erase_if(g_known, [&](const Known& k) { return k.slot >= first && k.slot < first + count; });
    for (size_t i = 0; i < count; ++i) {
        uint32_t handle = 0;
        uintptr_t record = 0, object = 0;
        std::memcpy(&handle, entries.data() + i * kSlot, sizeof handle);
        std::memcpy(&record, entries.data() + i * kSlot + 8, sizeof record);
        bool enemy = false;
        if (handle && record && copy(record + kObject, &object, sizeof object) && object && !(object & 7) &&
            class_of(game, object, enemy)) {
            g_known.push_back({first + i, object, enemy});
        }
    }
}

}  // namespace

std::vector<Actor> read() {
    std::vector<Actor> out;
    const auto game = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"game.bin"));
    uint32_t slots = 0;
    uintptr_t table = 0;
    if (!game || !copy(game + kCapacity, &slots, sizeof slots) || slots == 0 || slots > 0x10000 ||
        !copy(game + kRegistry, &table, sizeof table)) {
        return out;
    }
    scan(game, table, slots);
    for (const Known& k : g_known) {
        Actor a;
        bool enemy = false;
        int health[2] = {};
        // The object may be gone since its slice was read.
        if (!class_of(game, k.object, enemy, &a.pl0000) || enemy != k.enemy ||
            !copy(k.object + kPosition, a.position, sizeof a.position) ||
            !copy(k.object + kHealth, health, sizeof health)) {
            continue;
        }
        a.id = k.object;
        a.enemy = enemy;
        a.health = health[0];
        a.max_health = health[1];
        if (a.max_health <= 0 || a.health <= 0 || !std::isfinite(a.position[0]) || !std::isfinite(a.position[1]) ||
            !std::isfinite(a.position[2])) {
            continue;
        }
        out.push_back(a);
    }
    return out;
}

}  // namespace bench::actors
