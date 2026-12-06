// Ajoute nos réglages « FSR », « FSR 4 » et netteté (plus l'échelle de rendu de NAMS) dans le menu de NAMS (Écran (NAMS) > Anticrénelage).
// Tout se fait en mémoire : aucun fichier de NAMS n'est modifié.
#pragma once

#include <cstdint>
#include <string>

namespace menu {

// `base` est l'adresse où NAMS.exe est chargé. À appeler avant que NAMS ne construise son menu.
// Renvoie false, sans rien modifier, si cette version de NAMS n'est pas exactement celle attendue.
bool install(std::uint8_t* base);

// Valeurs des réglages, enregistrées dans <jeu>\nams\_internal\nier_fsr.json, que le launcher YP modifie aussi.
void refresh();                           // relit le fichier s'il a changé
void set_store(const std::wstring& path);  // autre fichier (tests) ; avant refresh() ou install()
bool fsr_enabled();
bool fsr4_enabled();  // version 4 plutôt que 3.1
float sharpness();    // 0 à 1
bool frame_generation_enabled();  // Off par défaut
// Mode de résolution de rendu (P2) : 0 Off (échelle de rendu de NAMS), 1 Native AA, 2 Quality, 3 Balanced,
// 4 Performance, 5 Ultra Performance. Lu au lancement du jeu.
int mode();

}  // namespace menu
