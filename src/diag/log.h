#pragma once

#include <string>

namespace diag {

// Ouvre nier_fsr.log à côté de la DLL (écrasé à chaque lancement).
void open_log();

// Ajoute une ligne horodatée (format printf, texte UTF-8). Ne touche pas au disque : un thread à part écrit la
// ligne aussitôt après.
void log(const char* format, ...);

// Dossier de la DLL, avec '\\' final.
std::wstring directory();

// Fichier drapeau de diagnostic, à côté de la DLL : regardé tous les 60 appels (un appel par image), dans la réponse
// gardée par diag::file_watch (aucun accès au disque).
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

// Chien de garde : note ce que fait chaque thread dans les appels qui peuvent attendre longtemps (verrous,
// FidelityFX, Present). Si l'un d'eux dure plus de 2 s, le journal reçoit le thread, la phase et les derniers
// événements. Coût : quelques écritures atomiques par appel.
namespace watch {
class Scope {
public:
    explicit Scope(const char* what, unsigned long long detail = 0);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    const char* what_;
    unsigned long long detail_;
};
}  // namespace watch

}  // namespace diag
