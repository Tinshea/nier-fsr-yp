// Option Blur du jeu forcée en mémoire, pour que le jeu calcule la vitesse des objets (P4) sans que l'utilisateur
// ait à activer Blur. Le flou de mouvement lui-même est déjà retiré par le plugin quand la vitesse des objets est
// demandée. Rien n'est écrit sur le disque : SystemData.dat reste tel quel.
//
// SystemData.dat (72 octets) est une copie des réglages du jeu ; Blur est l'entier de 32 bits à l'octet 40
// (0 coupé, 1 activé ; seule différence entre les deux fichiers relevés). Le plugin cherche en mémoire le bloc
// des octets 8 à 71 du fichier (Blur masqué), puis met Blur à 1 dans chaque copie trouvée, après avoir revérifié
// que le bloc est toujours là.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace blur_force {

constexpr std::size_t kFileSize = 72;
constexpr std::size_t kBlockStart = 8;           // début du bloc cherché dans le fichier
constexpr std::size_t kBlockSize = kFileSize - kBlockStart;
constexpr std::size_t kBlurInBlock = 40 - kBlockStart;  // position de Blur dans le bloc

// Positions (décalages) où le bloc apparaît dans `memory`, Blur ignoré. Les positions sont alignées sur 4 octets.
std::vector<std::size_t> find(const uint8_t* memory, std::size_t size, const uint8_t (&block)[kBlockSize]);

// La même recherche dans la mémoire du jeu, par morceaux copiés dans `buffer` (kScanBuffer octets) : une page libérée
// pendant la lecture est sautée, sans exception. Au plus `room` adresses dans `out` ; `block` lui-même n'est pas compté.
constexpr std::size_t kScanBuffer = 64 * 1024;
std::size_t scan_region(const uint8_t* base, std::size_t size, const uint8_t (&block)[kBlockSize], uint8_t* buffer,
                        uint8_t** out, std::size_t room);

// Le bloc est encore à `at` (Blur ignoré) : Blur est mis à 1 s'il valait 0. Vrai s'il a été changé. Mémoire libérée : faux, sans exception.
bool force_at(uint8_t* at, const uint8_t (&block)[kBlockSize]);

// À l'ouverture de la swap chain : lit SystemData.dat, cherche les copies en mémoire et, si `wanted`, garde Blur
// à 1 dans chacune (thread de fond). Une seule fois par lancement.
void start(bool wanted);

// Change le forçage en cours de partie (vitesse des objets activée ou coupée dans le menu). Coupé : chaque copie
// mise à 1 par le plugin revient à 0 si Blur était coupé dans SystemData.dat.
void set_wanted(bool wanted);

}  // namespace blur_force
