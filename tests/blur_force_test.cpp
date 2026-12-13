// Recherche des réglages du jeu en mémoire et forçage de Blur : sur de vrais contenus de SystemData.dat.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "fsr/blur_force.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

// NAMS tue le jeu à la première violation d'accès, même rattrapée : il ne doit y en avoir aucune.
static unsigned g_violations = 0;
static LONG CALLBACK count_violations(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) ++g_violations;
    return EXCEPTION_CONTINUE_SEARCH;
}

int main() {
    AddVectoredExceptionHandler(1, &count_violations);
    // SystemData.dat relevé avec Blur coupé (octet 40 à 0) ; avec Blur activé, seul l'octet 40 passe à 1.
    const uint8_t file[blur_force::kFileSize] = {
        0x49, 0x72, 0x60, 0x0c, 0x01, 0x00, 0x10, 0x01, 0x00, 0x0a, 0x00, 0x00, 0xa0, 0x05, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
        0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    uint8_t block[blur_force::kBlockSize];
    std::memcpy(block, file + blur_force::kBlockStart, sizeof(block));

    // Une mémoire avec deux copies (une coupée, une déjà activée) et un bloc voisin presque identique.
    uint8_t memory[1024] = {};
    std::memcpy(memory + 100, block, sizeof(block));
    std::memcpy(memory + 400, block, sizeof(block));
    memory[400 + blur_force::kBlurInBlock] = 1;
    std::memcpy(memory + 700, block, sizeof(block));
    memory[700 + 4] = 0x40;  // hauteur différente : pas les réglages
    const auto found = blur_force::find(memory, sizeof(memory), block);
    CHECK(found.size() == 2 && found[0] == 100 && found[1] == 400);

    CHECK(blur_force::force_at(memory + 100, block));
    CHECK(memory[100 + blur_force::kBlurInBlock] == 1);
    CHECK(!blur_force::force_at(memory + 100, block));  // déjà à 1
    CHECK(!blur_force::force_at(memory + 400, block));  // déjà à 1
    CHECK(!blur_force::force_at(memory + 700, block));  // pas les réglages : rien n'est écrit
    CHECK(memory[700 + blur_force::kBlurInBlock] == 0);
    // Les autres octets ne bougent pas.
    CHECK(std::memcmp(memory + 100, block, blur_force::kBlurInBlock) == 0);

    // Mémoire du jeu : des copies à cheval sur deux morceaux, et des pages rendues au milieu, comme au changement de lieu.
    constexpr size_t kSize = 4 * blur_force::kScanBuffer;
    auto* region = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(region);
    std::vector<uint8_t> buffer(blur_force::kScanBuffer);
    uint8_t* hits[4] = {};
    const auto scan = [&](size_t room) {
        return blur_force::scan_region(region, kSize, block, buffer.data(), hits, room);
    };
    for (size_t at = blur_force::kScanBuffer - 128; at <= blur_force::kScanBuffer + 64; at += 4) {
        std::memcpy(region + at, block, sizeof(block));
        CHECK(scan(4) == 1 && hits[0] == region + at);  // ni manquée, ni comptée deux fois
        std::memset(region + at, 0, sizeof(block));
    }
    uint8_t* const early = region + 4096 + 8;
    uint8_t* const lost = region + 2 * blur_force::kScanBuffer + 8192;
    uint8_t* const last = region + kSize - sizeof(block);
    for (uint8_t* at : {early, lost, last}) std::memcpy(at, block, sizeof(block));
    CHECK(scan(4) == 3 && hits[0] == early && hits[1] == lost && hits[2] == last && scan(2) == 2);
    CHECK(VirtualFree(lost, 4096, MEM_DECOMMIT));
    CHECK(scan(4) == 2 && hits[0] == early && hits[1] == last);
    CHECK(!blur_force::force_at(lost, block) && blur_force::force_at(last, block) && last[blur_force::kBlurInBlock] == 1);
    CHECK(VirtualFree(region, 0, MEM_RELEASE));
    CHECK(scan(4) == 0 && !blur_force::force_at(early, block));
    CHECK(blur_force::scan_region(block, sizeof(block), block, buffer.data(), hits, 4) == 0);  // le modèle lui-même
    CHECK(g_violations == 0);
    std::printf("Blur : recherche et forçage corrects\n");
    return 0;
}
