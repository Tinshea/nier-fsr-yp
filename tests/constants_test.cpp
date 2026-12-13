// La lecture d'un tampon libéré par le jeu ne doit lever aucune exception : NAMS traite toute
// violation d'accès comme un plantage avant que nos __except ne la voient.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "capture/constants.h"

namespace {

std::atomic<int> g_access_violations{0};

LONG CALLBACK count_access_violations(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ++g_access_violations;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

int main() {
    AddVectoredExceptionHandler(1, &count_access_violations);
    constexpr size_t kSize = 65536;
    void* memory = VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (memory == nullptr) {
        return 1;
    }
    capture::constants::track(0x10000000, kSize, memory);
    VirtualFree(memory, 0, MEM_RELEASE);

    capture::constants::begin();
    capture::constants::record(0, "test", "graphics", 0, 0x10000000 + 256);
    capture::constants::write(99);

    // Le jeu recrée ses tampons : un nouveau peut recouvrir l'adresse GPU d'anciens, jamais signalés comme libérés.
    static unsigned char old_data[256];
    static unsigned char new_data[4096];
    std::memset(new_data, 7, sizeof(new_data));
    capture::constants::track(0x20000100, sizeof(old_data), old_data);
    capture::constants::track(0x20000000, sizeof(new_data), new_data);
    unsigned char out[64] = {};
    if (!capture::constants::read(0x20000180, out, sizeof(out)) || out[0] != 7) {
        std::printf("ECHEC : un ancien tampon masque le nouveau\n");
        return 1;
    }

    // Chaque fil garde le dernier tampon trouvé : un remplacement doit se voir dès la lecture suivante, une lecture qui
    // dépasse reste refusée, et le voisin n'est pas masqué.
    static unsigned char newer_data[4096], neighbour[256];
    std::memset(newer_data, 8, sizeof(newer_data));
    std::memset(neighbour, 9, sizeof(neighbour));
    capture::constants::track(0x20000000, sizeof(newer_data), newer_data);
    if (!capture::constants::read(0x20000180, out, sizeof(out)) || out[0] != 8) {
        std::printf("ECHEC : lecture de l'ancien tampon apres son remplacement\n");
        return 1;
    }
    capture::constants::track(0x20001000, sizeof(neighbour), neighbour);
    if (capture::constants::read(0x20000FF0, out, sizeof(out)) || !capture::constants::read(0x20001000, out, 64) ||
        out[0] != 9 || capture::constants::read(0x20001100, out, 1) || !capture::constants::read(0x20000FC0, out, 64) ||
        out[0] != 8) {
        std::printf("ECHEC : limites d'un tampon\n");
        return 1;
    }
    if (!capture::constants::read(0x20001000, out, 64) || out[0] != 9) {  // juste après une lecture dans le voisin
        std::printf("ECHEC : le dernier tampon trouve cache son voisin\n");
        return 1;
    }

    if (g_access_violations != 0) {
        std::printf("ECHEC : %d violation(s) d'acces\n", g_access_violations.load());
        return 1;
    }
    return 0;
}
