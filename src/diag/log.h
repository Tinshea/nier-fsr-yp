#pragma once

#include <string>

namespace diag {

// Ouvre nier_fsr.log à côté de la DLL (écrasé à chaque lancement).
void open_log();

// Ajoute une ligne horodatée (format printf, texte UTF-8).
void log(const char* format, ...);

// Dossier de la DLL, avec '\\' final.
std::wstring directory();

}  // namespace diag
