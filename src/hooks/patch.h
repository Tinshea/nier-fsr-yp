// Remplacement de pointeurs de fonctions : table d'imports (IAT) et vtables COM.
#pragma once

namespace hooks {

// Remplace l'import `dll!function` du module principal du processus (NAMS.exe en jeu).
// `original` reçoit l'ancienne adresse. Renvoie false si l'import n'existe pas.
bool patch_import(const char* dll, const char* function, void* detour, void** original);

// La même chose dans la table d'imports de `module`. `function` peut être un numéro (MAKEINTRESOURCEA).
bool patch_module_import(void* module, const char* dll, const char* function, void* detour, void** original);

// Remplace la case `slot` de la vtable de `object`. Sans effet si cette vtable est déjà patchée.
bool patch_vtable(void* object, unsigned slot, void* detour);

// Ancienne fonction de la case `slot` pour la vtable de `object`.
void* vtable_original(void* object, unsigned slot);

template <typename Function>
Function original_of(void* object, unsigned slot) {
    return reinterpret_cast<Function>(vtable_original(object, slot));
}

// Comme original_of, avec un cache par thread : pour les appels très fréquents (dessins).
template <typename Function>
Function original_cached(void* object, unsigned slot) {
    struct Entry {
        void** table;
        void* original;
    };
    static thread_local Entry cache[64] = {};
    void** table = *static_cast<void***>(object);
    Entry& entry = cache[slot % 64];
    if (entry.table != table) {
        entry = {table, vtable_original(object, slot)};
    }
    return reinterpret_cast<Function>(entry.original);
}

}  // namespace hooks
