#pragma once

#include <string>

namespace diag {

// Ouvre nier_fsr.log à côté de la DLL (écrasé à chaque lancement).
void open_log();

// Ajoute une ligne horodatée (format printf, texte UTF-8).
void log(const char* format, ...);

// Dossier de la DLL, avec '\\' final.
std::wstring directory();

// Fichier drapeau de diagnostic, à côté de la DLL : relu tous les 60 appels (un appel par image).
// Chaque apparition ou disparition est notée dans le journal. Un seul thread à la fois.
class Flag {
public:
    explicit Flag(const wchar_t* name) : name_(name) {}
    bool read();

private:
    const wchar_t* name_;
    unsigned calls_ = 0;
    bool on_ = false;
};

}  // namespace diag
