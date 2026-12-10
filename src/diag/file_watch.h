// Fichiers surveillés hors du thread de Present (notes/bench/b4.md, b4_s49) : un accès au disque peut bloquer des
// centaines de millisecondes (antivirus, disque occupé). Les fichiers drapeaux, de commande et de réglages que le
// plugin regarde à chaque image sont vérifiés par un thread à part toutes les 250 ms ; les appels ne lisent que la
// réponse gardée en mémoire. Le premier appel pour un chemin l'inscrit et répond « absent » jusqu'à la première
// vérification.
#pragma once

#include <windows.h>

#include <string>

namespace diag::file_watch {

// Le fichier (ou dossier) existe.
bool exists(const std::wstring& path);

// Date de dernière écriture du fichier ; zéro s'il est absent.
FILETIME stamp(const std::wstring& path);

}  // namespace diag::file_watch
