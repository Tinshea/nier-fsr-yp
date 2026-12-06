// Statistiques du benchmark : moyenne, centiles et à-coups sur des temps d'image connus.
#include <cmath>
#include <cstdio>
#include <vector>

#include "diag/bench.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    CHECK(diag::bench::summarize({}).frames == 0);

    // 990 images de 10 ms et 10 images de 40 ms (un à-coup chacune).
    std::vector<double> times(990, 10.0);
    times.insert(times.end(), 10, 40.0);
    const auto s = diag::bench::summarize(times);
    CHECK(s.frames == 1000);
    CHECK(std::fabs(s.seconds - 10.3) < 1e-9);
    CHECK(std::fabs(s.average_fps - 1000.0 / 10.3) < 1e-6);
    CHECK(s.worst_ms == 40.0);
    CHECK(s.hitches == 10);
    // Les 1 % les plus lents sont exactement les 10 images de 40 ms : le 99e centile en fait partie.
    CHECK(std::fabs(s.low1_fps - 25.0) < 1e-9);
    CHECK(std::fabs(s.low01_fps - 25.0) < 1e-9);

    // Régulier : aucun écart.
    const auto even = diag::bench::summarize(std::vector<double>(500, 8.0));
    CHECK(even.hitches == 0 && std::fabs(even.low1_fps - 125.0) < 1e-9 && std::fabs(even.average_fps - 125.0) < 1e-9);
    // Une image lente isolée sur 1000 n'est pas dans le 1 % le plus lent (10 images).
    std::vector<double> one(999, 10.0);
    one.push_back(80.0);
    const auto single = diag::bench::summarize(one);
    CHECK(single.hitches == 1 && std::fabs(single.low1_fps - 100.0) < 1e-9 && std::fabs(single.low01_fps - 12.5) < 1e-9);
    return 0;
}
