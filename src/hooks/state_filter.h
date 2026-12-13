// "Skip Repeated Commands" (menu, Off by default; notes/bench/b4.md, "Repeated commands left out of NAMS's queue").
//
// Every D3D11 call of the game becomes a command of 64 bytes in a queue that another thread of NAMS.exe reads, in batches of 512.
// One in five sets the vertex format, the index buffer or a shader that is already set: the reading side compares and does
// nothing. While the option is on, such a command is not queued.
//
// Left out only if the same batch already holds the same value and, since then, only commands whose code in NAMS cannot change these
// four states (vertex buffers, textures, views, constants, draws, updates). Anything else, or a new batch: all is forgotten.
//
// The proof runs along: after each command, the reading side compares what we believe with NAMS's real state. Nothing
// is left out before two million commands have agreed; the first difference turns the option off until the game is restarted.
//
// Two jumps of 5 bytes in the code of NAMS.exe, in memory, each written at once, when the option is first turned on. The code concerned
// is first compared with the known build: one byte of difference and nothing is changed. The jumps stay once put.
//
// Trials: "on", "off", "check" (compare, leave nothing out) or "menu" in nier_fsr_bench\statefilter.txt.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hooks::state_filter {

// Present thread, once a frame: follows the menu or the command, reports.
void update(bool setting);

struct Command {
    uint32_t kind, unused;
    uint64_t set, value;     // set: 1 with a value, 0 without
    uint64_t place;          // index buffer only: offset, and 4 bytes NAMS does not fill
    uint64_t rest[4];
};
static_assert(sizeof(Command) == 64);

// What the commands of one batch have set so far.
class Held {
public:
    struct State {
        bool known = false;
        uint64_t set = 0, value = 0, place = 0;
    };
    // Takes the next command of the batch; true when it only repeats what is set.
    bool next(const Command& command);
    void forget();
    const State& format() const { return states_[0]; }
    const State& index() const { return states_[1]; }
    const State& vertex_shader() const { return states_[2]; }
    const State& pixel_shader() const { return states_[3]; }
    bool any() const { return any_; }

private:
    State states_[4];
    bool any_ = false;
};

// Number of states that differ from NAMS's own (`nams`: where NAMS.exe is loaded).
int differences(const Held& held, const unsigned char* nams);

enum class Mode { off, check, skip };

// Both jumps, once. False when a byte differs from the known build: nothing is changed.
bool install(unsigned char* nams);
void set_mode(Mode mode);

struct Counts {
    uint64_t pushed, skipped, compared, different;
};
Counts counts();
constexpr uint64_t kProof = 2'000'000;  // commands compared before any is left out

}  // namespace hooks::state_filter
