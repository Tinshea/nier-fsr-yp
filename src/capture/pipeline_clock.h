// Compteurs des pipelines créés par le jeu (tous threads), lus par le benchmark pour expliquer les à-coups :
// nombre de créations et temps passé dedans, en ticks de QueryPerformanceCounter.
#pragma once

#include <atomic>
#include <cstdint>

namespace capture::pipeline_clock {

inline std::atomic<uint64_t> created{0};
inline std::atomic<uint64_t> ticks{0};

}  // namespace capture::pipeline_clock
