// The display request of a benchmark run is seen by Windows, and goes away with the object.
#include "bench/keep_awake.h"

#include <powrprof.h>

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

bool display_required() {
    ULONG state = 0;
    if (CallNtPowerInformation(SystemExecutionState, nullptr, 0, &state, sizeof(state)) != 0) {
        std::printf("FAILED: cannot read the execution state\n");
        std::exit(1);
    }
    return (state & ES_DISPLAY_REQUIRED) != 0;
}

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        std::exit(1);
    }
}

}  // namespace

int main() {
    const bool before = display_required();
    auto awake = std::make_unique<bench::KeepAwake>();
    check(awake->active(), "request accepted");
    check(display_required(), "display required while the object lives");
    awake.reset();
    // Another program (a video, a game) may hold its own request: only compare with the state found at the start.
    if (!before) check(!display_required(), "request gone with the object");
    std::printf("ok%s\n", before ? " (another program already kept the display on)" : "");
    return 0;
}
