// Recherche des réglages du jeu en mémoire et forçage de Blur : sur de vrais contenus de SystemData.dat.
#include <cstdio>
#include <cstring>

#include "fsr/blur_force.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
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
    std::printf("Blur : recherche et forçage corrects\n");
    return 0;
}
