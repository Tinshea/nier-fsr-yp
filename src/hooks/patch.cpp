#include "hooks/patch.h"

#include <windows.h>

#include <cstring>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <utility>

namespace hooks {
namespace {

std::shared_mutex g_mutex;
std::map<std::pair<void**, unsigned>, void*> g_originals;
struct Grouped {
    void* detour;
    int group;
};
std::map<std::pair<void**, unsigned>, Grouped> g_grouped;
std::map<int, bool> g_group_off;  // groupes rendus au jeu

bool write_pointer(void** address, void* value) {
    DWORD protection = 0;
    if (!VirtualProtect(address, sizeof(void*), PAGE_READWRITE, &protection)) {
        return false;
    }
    InterlockedExchangePointer(address, value);
    VirtualProtect(address, sizeof(void*), protection, &protection);
    return true;
}

}  // namespace

bool patch_import(const char* dll, const char* function, void* detour, void** original) {
    return patch_module_import(GetModuleHandleW(nullptr), dll, function, detour, original);
}

bool patch_module_import(void* module, const char* dll, const char* function, void* detour, void** original) {
    auto* base = static_cast<unsigned char*>(module);
    if (!base) {
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (directory.VirtualAddress == 0) {
        return false;
    }
    for (auto* import = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
         import->Name != 0; ++import) {
        if (_stricmp(reinterpret_cast<const char*>(base + import->Name), dll) != 0 || import->OriginalFirstThunk == 0) {
            continue;
        }
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + import->OriginalFirstThunk);
        auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + import->FirstThunk);
        // Certains imports se font par numéro (d3d12.lib) : on compare alors l'adresse déjà résolue.
        const HMODULE library = GetModuleHandleA(dll);
        const auto* target = library ? reinterpret_cast<const void*>(GetProcAddress(library, function)) : nullptr;
        for (; names->u1.AddressOfData != 0; ++names, ++addresses) {
            auto** slot = reinterpret_cast<void**>(&addresses->u1.Function);
            bool match = target != nullptr && *slot == target;
            if (!match && IS_INTRESOURCE(function)) {
                match = IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal) &&
                        IMAGE_ORDINAL64(names->u1.Ordinal) == reinterpret_cast<ULONG_PTR>(function);
            } else if (!match && !IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) {
                const auto* entry =
                    reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                match = std::strcmp(entry->Name, function) == 0;
            }
            if (!match) {
                continue;
            }
            *original = *slot;
            return write_pointer(slot, detour);
        }
    }
    return false;
}

bool patch_vtable(void* object, unsigned slot, void* detour, int group) {
    void** table = *static_cast<void***>(object);
    const std::unique_lock lock(g_mutex);
    if (g_originals.contains({table, slot})) {
        return true;
    }
    // L'original est enregistré avant la bascule : un autre thread peut appeler aussitôt.
    g_originals[{table, slot}] = table[slot];
    if (group != 0) {
        g_grouped[{table, slot}] = {detour, group};
        if (g_group_off[group]) {
            return true;  // groupe rendu au jeu : la case sera prise quand il reviendra
        }
    }
    if (!write_pointer(&table[slot], detour)) {
        g_originals.erase({table, slot});
        return false;
    }
    return true;
}

GroupSwitch set_group_active(int group, bool active) {
    GroupSwitch out;
    const std::unique_lock lock(g_mutex);
    g_group_off[group] = !active;
    for (const auto& [key, grouped] : g_grouped) {
        if (grouped.group != group) continue;
        void** cell = &key.first[key.second];
        void* original = g_originals[key];
        void* from = active ? original : grouped.detour;
        void* to = active ? grouped.detour : original;
        if (*cell == to) continue;
        if (*cell != from) {
            ++out.kept;  // quelqu'un d'autre a pris la case après nous : on ne défait pas son travail
            continue;
        }
        if (write_pointer(cell, to)) ++out.switched;
    }
    return out;
}

bool group_active(int group) {
    const std::shared_lock lock(g_mutex);
    const auto found = g_group_off.find(group);
    return found == g_group_off.end() || !found->second;
}

void* vtable_original(void* object, unsigned slot) {
    void** table = *static_cast<void***>(object);
    const std::shared_lock lock(g_mutex);
    const auto found = g_originals.find({table, slot});
    return found == g_originals.end() ? nullptr : found->second;
}

}  // namespace hooks
