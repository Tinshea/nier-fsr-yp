// Ajoute nos réglages « FSR », « FSR 4 » et netteté (plus l'échelle de rendu de NAMS) dans le menu de NAMS (Écran (NAMS) > Anticrénelage).
// Tout se fait en mémoire : aucun fichier de NAMS n'est modifié.
#pragma once

#include <cstdint>

namespace menu {

// `base` est l'adresse où NAMS.exe est chargé. À appeler avant que NAMS ne construise son menu.
// Renvoie false, sans rien modifier, si cette version de NAMS n'est pas exactement celle attendue.
bool install(std::uint8_t* base);

// Valeurs des réglages, enregistrées dans nier_fsr.settings.json à côté de la DLL.
bool fsr_enabled();
bool fsr4_enabled();  // version 4 plutôt que 3.1
float sharpness();    // 0 à 1
bool frame_generation_enabled();  // Off par défaut

}  // namespace menu
