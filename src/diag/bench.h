// Mesure des temps d'image pendant un segment demandé par un fichier : nier_fsr_bench.flag, dont le contenu
// (un mot) est le nom du segment. Le segment dure tant que le fichier existe ; à sa disparition, une ligne est
// ajoutée à nier_fsr_bench.csv (à côté de la DLL). Aucun coût hors segment.
#pragma once

#include <vector>

namespace diag::bench {

struct Stats {
    unsigned frames = 0;
    double seconds = 0;
    double average_fps = 0;
    double low1_fps = 0;    // 1000 / 99e centile du temps d'image
    double low01_fps = 0;   // 1000 / 99,9e centile
    double worst_ms = 0;
    unsigned hitches = 0;   // images plus de deux fois plus longues que la médiane, et d'au moins 12 ms
};

Stats summarize(const std::vector<double>& frame_ms);

// Une image : durée en millisecondes depuis la précédente. Un seul thread (la présentation du jeu).
void frame(double ms);

}  // namespace diag::bench
