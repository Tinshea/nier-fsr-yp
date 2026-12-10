#include "hooks/spin_fix.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "diag/log.h"
#include "menu/menu.h"

namespace hooks::spin_fix {
namespace {

// cmp edx, 989680h (10 000 000 ns), followed by jae (near "0F 83" or short "73").
constexpr unsigned char kCompare[] = {0x81, 0xFA, 0x80, 0x96, 0x98, 0x00};
constexpr size_t kByte = 4;  // the 0x98
constexpr unsigned char kOriginal = 0x98, kPatched = 0x03;

std::vector<unsigned char*> g_places;
bool g_searched = false, g_applied = false;

void search() {
    g_searched = true;
    const auto base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (!base) return;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    std::vector<unsigned char*> found;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        unsigned char* start = base + section->VirtualAddress;
        const size_t size = section->Misc.VirtualSize;
        for (size_t at = 0; at + sizeof(kCompare) + 2 <= size; ++at) {
            if (std::memcmp(start + at, kCompare, sizeof(kCompare)) != 0) continue;
            const unsigned char* next = start + at + sizeof(kCompare);
            if (next[0] == 0x73 || (next[0] == 0x0F && next[1] == 0x83)) found.push_back(start + at);
        }
    }
    if (found.size() == 2) {
        g_places = found;
        diag::log("attente des ouvriers de NAMS : 2 boucles trouvées (+0x%llx, +0x%llx)",
                  static_cast<unsigned long long>(found[0] - base), static_cast<unsigned long long>(found[1] - base));
    } else {
        diag::log("attente des ouvriers de NAMS : %zu endroits trouvés au lieu de 2, rien n'est changé", found.size());
    }
}

bool write(unsigned char value) {
    for (unsigned char* place : g_places) {
        unsigned char* target = place + kByte;
        DWORD old = 0;
        if (!VirtualProtect(target, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
        *reinterpret_cast<volatile unsigned char*>(target) = value;  // one byte: never seen half written
        VirtualProtect(target, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), target, 1);
    }
    return true;
}

}  // namespace

void update() {
    // Off when the menu says so, or for a comparison while nier_fsr_spinwait.flag exists.
    static diag::Flag keep{L"nier_fsr_spinwait.flag"};
    const bool wanted = menu::worker_sleep_enabled() && !keep.read();
    if (wanted == g_applied) return;
    if (!g_searched) search();
    if (g_places.empty()) {
        g_applied = wanted;  // nothing to do; logged once by search()
        return;
    }
    if (write(wanted ? kPatched : kOriginal)) {
        g_applied = wanted;
        diag::log("attente des ouvriers de NAMS : %s", wanted ? "mise en veille après 0,23 ms"
                                                               : "rendue à l'origine (10 ms)");
    } else {
        diag::log("attente des ouvriers de NAMS : écriture refusée (%lu)", GetLastError());
        g_places.clear();
    }
}

}  // namespace hooks::spin_fix
