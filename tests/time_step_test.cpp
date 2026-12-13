// Jump control, motion steps and button memory above 60 FPS, without the game: a function with the arithmetic of game.bin+0x471960, jumps put in
// machine code written here, and the recorded frame times of a real run.
//
// "time_step_test <recorded frame times>": the test. "time_step_test game <game.bin>": by hand, also runs the game's own
// function, from the file, with the jumps in place.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "hooks/time_step.h"

#define CHECK(condition)                                     \
    if (!(condition)) {                                      \
        std::printf("line %d: %s\n", __LINE__, #condition); \
        return 1;                                            \
    }

using namespace hooks;

namespace {

alignas(16) unsigned char g_player[0x16f10];
float& field(size_t at) { return *reinterpret_cast<float*>(g_player + at); }
int& flag(size_t at) { return *reinterpret_cast<int*>(g_player + at); }

// Same mix as the game's, the direction left out: x takes the speed, z half of it.
void control(unsigned char* player, float speed, int along, int fast) {
    const auto f = [player](size_t at) -> float& { return *reinterpret_cast<float*>(player + at); };
    if (*reinterpret_cast<int*>(player + 0x16f0c)) speed = 0;
    const bool input = f(0x1434) > 300;
    const float share = along ? 0.0f : input ? (fast ? 0.5f : 0.9f) : 0.93f;
    const float wanted = input || along ? speed : 0;
    f(0x1490) = share * f(0x1490) + (1 - share) * wanted;
    f(0x1498) = share * f(0x1498) + (1 - share) * wanted * 0.5f;
}

struct Flight {
    float length = 0, speed = 0, side = 0;
};
// One second in the air from a speed of 0.2 units per 60th, as the game adds it up: speed times step.
Flight fly(time_step::AirControl original, unsigned rate, bool corrected, float speed, int fast) {
    const float step = 60.0f / static_cast<float>(rate);
    field(0x1490) = 0.2f;
    field(0x1498) = -0.1f;
    Flight out;
    for (unsigned i = 0; i < rate; ++i) {
        if (!corrected || !time_step::steer(original, g_player, speed, 0, fast, step)) original(g_player, speed, 0, fast);
        out.length += field(0x1490) * step;
    }
    out.speed = field(0x1490);
    out.side = field(0x1498);
    return out;
}

int check_air(time_step::AirControl original) {
    for (const float input : {0.0f, 1000.0f}) {
        for (const int fast : {0, 1}) {
            field(0x1434) = input;
            const Flight sixty = fly(original, 60, true, 0.15f, fast);
            CHECK(sixty.length == fly(original, 60, false, 0.15f, fast).length);  // at 60 FPS: the game as it is
            for (const unsigned rate : {90u, 161u, 240u}) {
                const Flight now = fly(original, rate, true, 0.15f, fast), before = fly(original, rate, false, 0.15f, fast);
                std::printf("input %d fast %d, %u FPS: %.3f (60 FPS %.3f, without the option %.3f)\n", input > 0, fast, rate,
                            now.length, sixty.length, before.length);
                // Same speeds at the same times: what is left is the size of the steps that add up.
                CHECK(std::fabs(now.speed - sixty.speed) < 1e-4f && std::fabs(now.side - sixty.side) < 1e-4f);
                CHECK(std::fabs(now.length - sixty.length) < 0.11f);
                if (input == 0) CHECK(std::fabs(now.length - sixty.length) < 0.1f * std::fabs(before.length - sixty.length));
            }
        }
    }
    // Nothing is written when there is nothing to correct.
    field(0x1434) = 1000;
    field(0x1490) = 0.2f;
    field(0x1498) = -0.1f;
    CHECK(!time_step::steer(original, g_player, 0.15f, 1, 0, 0.4f));  // no share of the old speed
    for (const float step : {1.0f, 2.0f, 0.0f, -1.0f, std::nanf("")}) {
        CHECK(!time_step::steer(original, g_player, 0.15f, 0, 0, step));
    }
    CHECK(field(0x1490) == 0.2f && field(0x1498) == -0.1f);
    return 0;
}

int check_steps(const char* path) {
    std::vector<float> times;
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line[0] != '#') times.push_back(std::stof(line));
    }
    CHECK(times.size() > 4000);
    time_step::StepMean steps;
    double jumps = 0, even_jumps = 0, worst = 0;
    float even_before = 0;
    unsigned hitches = 0;
    for (size_t i = 0; i < times.size(); ++i) {
        const float even = steps.next(times[i]);
        CHECK(even > 0);
        if (i > 100) {
            if (even == times[i]) ++hitches;
            jumps += std::pow(times[i] - times[i - 1], 2);
            even_jumps += std::pow(even - even_before, 2);
            worst = std::fmax(worst, std::fabs(steps.owed()));
        }
        even_before = even;
    }
    std::printf("%zu frames, %u hitches kept, jumps of %.3f ms -> %.3f ms, at most %.1f ms owed\n", times.size(), hitches,
                std::sqrt(jumps / times.size()), std::sqrt(even_jumps / times.size()), worst);
    CHECK(even_jumps < 0.5 * jumps && worst < 60);

    // Regular noise: far steadier, and the clock is kept.
    steps.reset();
    double given = 0, real = 0, most = 0;
    for (int i = 0; i < 20000; ++i) {
        const float step = i % 2 ? 5.6f : 6.8f;
        const float even = steps.next(step);
        real += step;
        given += even;
        if (i > 1000) most = std::fmax(most, std::fabs(even - 6.2));
    }
    CHECK(most < 0.02 && std::fabs(real - given - steps.owed()) < 0.2 && std::fabs(steps.owed()) < 10);
    // One hitch: its true length, and the next frames unchanged. A new frame rate: followed in a few frames, all time given back.
    const float before = steps.next(6.2f);
    CHECK(steps.next(40) == 40 && std::fabs(steps.next(6.2f) - before) < 0.1f);
    for (int i = 0; i < 4; ++i) steps.next(16);
    CHECK(std::fabs(steps.next(16) - 16) < 0.4f);
    for (int i = 0; i < 2000; ++i) steps.next(16);
    CHECK(std::fabs(steps.owed()) < 0.1);
    return 0;
}

// How long a press is remembered, in ms: the game takes 1 off 20 on every tick.
int check_presses() {
    for (const unsigned rate : {30u, 60u, 75u, 136u, 161u, 240u, 360u}) {
        time_step::SixtyClock clock;
        const float step = 60.0f / static_cast<float>(rate);
        for (unsigned start = 0; start < 7; ++start) {
            clock.next(step);
            int left = 20;
            unsigned frames = 0;
            for (; left > 0; ++frames) left -= clock.next(step);
            const double kept = 1000.0 * frames / rate;
            CHECK(rate <= 60 ? frames == 20 : std::fabs(kept - 333.3) < 17.0);  // within one 60th
        }
    }
    time_step::SixtyClock clock;
    for (const float odd : {1.0f, 2.0f, 0.0f, -1.0f, std::nanf("")}) CHECK(clock.next(odd));  // the game as it is
    unsigned ticks = 0;
    for (int i = 0; i < 14400; ++i) ticks += clock.next(i % 2 ? 0.3f : 0.2f);
    CHECK(ticks >= 3598 && ticks <= 3600);
    return 0;
}

int g_seen = 0;
using Sum = int (*)(int, int);
Sum g_sum = nullptr;
int sum_and_count(int a, int b) {
    ++g_seen;
    return g_sum(a, b) + 1000;
}

int check_redirect() {
    auto* const code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(code);
    std::memset(code, 0xCC, 4096);
    // +0: mov rax, rsp ; mov [rax+18h], rbx ; lea eax, [rcx+rdx] ; ret
    const unsigned char sum[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18, 0x8D, 0x04, 0x11, 0xC3};
    std::memcpy(code, sum, sizeof(sum));
    // +64: sub rsp, 28h ; nop x5 ; call +0 ; add rsp, 28h ; ret   (the call at +73: 8 aligned bytes hold it)
    unsigned char caller[] = {0x48, 0x83, 0xEC, 0x28, 0x90, 0x90, 0x90, 0x90, 0x90, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3};
    const int32_t away = -(64 + 14);
    std::memcpy(caller + 10, &away, 4);
    std::memcpy(code + 64, caller, sizeof(caller));
    DWORD before = 0;
    CHECK(VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &before));
    const auto direct = reinterpret_cast<Sum>(code), called = reinterpret_cast<Sum>(code + 64);
    CHECK(direct(2, 3) == 5 && called(2, 3) == 5);

    void* original = nullptr;
    CHECK(!time_step::redirect(code + 70, true, 0, reinterpret_cast<void*>(&sum_and_count), &original));   // not a call
    CHECK(!time_step::redirect(code + 4, false, 7, reinterpret_cast<void*>(&sum_and_count), &original));   // over 8 bytes
    CHECK(!time_step::redirect(code, false, 4, reinterpret_cast<void*>(&sum_and_count), &original));       // less than a jump
    CHECK(direct(2, 3) == 5 && called(2, 3) == 5 && g_seen == 0);

    CHECK(time_step::redirect(code + 73, true, 0, reinterpret_cast<void*>(&sum_and_count), &original));
    g_sum = reinterpret_cast<Sum>(original);
    CHECK(original == code && called(2, 3) == 1005 && g_seen == 1 && direct(2, 3) == 5);
    CHECK(time_step::redirect(code, false, 7, reinterpret_cast<void*>(&sum_and_count), &original));
    g_sum = reinterpret_cast<Sum>(original);
    CHECK(direct(2, 3) == 1005 && g_seen == 2);
    MEMORY_BASIC_INFORMATION info{};
    VirtualQuery(code, &info, sizeof(info));
    CHECK(info.Protect == PAGE_EXECUTE_READ);
    std::vector<unsigned char> other(0x1100000);
    CHECK(!time_step::install(other.data()) && !time_step::install(nullptr));  // another build
    return 0;
}

// The game's file laid out as Windows does, nothing run but the function under test.
int check_game(const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
    CHECK(bytes.size() > 4096);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        bytes.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data())->e_lfanew);
    auto* const game = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(game);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        std::memcpy(game + section->VirtualAddress, bytes.data() + section->PointerToRawData, section->SizeOfRawData);
    }
    const auto air = reinterpret_cast<time_step::AirControl>(game + 0x471960);
    if (const int line = check_air(air)) return line;
    // What the main loop calls at the hooked place would run the game: in this copy, it returns at once.
    game[0x75eed1 + 5 + *reinterpret_cast<int32_t*>(game + 0x75eed1 + 1)] = 0xC3;
    CHECK(time_step::install(game) && game[0x471960] == 0xE9 && game[0x75eed1] == 0xE8);
    const auto mix = [&](float step) {
        *reinterpret_cast<float*>(game + 0x102a310) = step;
        field(0x1434) = 0;
        field(0x1490) = 0.2f;
        field(0x1498) = -0.1f;
        air(g_player, 0.15f, 0, 0);
        return field(0x1490) / 0.2f;
    };
    CHECK(std::fabs(mix(0.5f) - 0.93f) < 1e-5f);  // off
    time_step::set_on(true, false, false);
    CHECK(std::fabs(mix(0.5f) - std::sqrt(0.93f)) < 1e-5f && std::fabs(mix(1.0f) - 0.93f) < 1e-5f);
    time_step::set_on(false, false, false);
    CHECK(std::fabs(mix(0.5f) - 0.93f) < 1e-5f);

    // The game's own countdown of the eight remembered presses.
    CHECK(game[0x52b220] == 0xE9);
    alignas(16) static unsigned char buttons[0x800];
    const auto countdown = reinterpret_cast<void (*)(unsigned char*)>(game + 0x52b220);
    const auto frame = reinterpret_cast<void* (*)(void*)>(game + 0x75eed1 + 5 + *reinterpret_cast<int32_t*>(game + 0x75eed1 + 1));
    const auto kept = [&](float step) {
        *reinterpret_cast<float*>(game + 0x102a310) = step;
        for (int i = 0; i < 8; ++i) *reinterpret_cast<int*>(buttons + 0x770 + 4 * i) = 20 - i;
        int frames = 0;
        for (; *reinterpret_cast<int*>(buttons + 0x770) > 0 && frames < 1000; ++frames) {
            frame(nullptr);
            countdown(buttons);
        }
        for (int i = 0; i < 8; ++i) if (*reinterpret_cast<int*>(buttons + 0x770 + 4 * i) != 0) return -1;
        return frames;
    };
    CHECK(kept(0.5f) == 20);  // off
    time_step::set_on(false, false, true);
    CHECK(kept(0.5f) == 40 && kept(0.25f) == 80 && kept(1.0f) == 20 && kept(2.0f) == 20);
    time_step::set_on(false, false, false);
    CHECK(kept(0.25f) == 20);
    std::printf("game.bin: the game's own function, corrected\n");
    return 0;
}

}  // namespace

int main(int count, char** arguments) {
    CHECK(count >= 2);
    if (std::strcmp(arguments[1], "game") == 0) return count == 3 ? check_game(arguments[2]) : 1;
    if (check_air(&control) || check_steps(arguments[1]) || check_presses() || check_redirect()) return 1;
    std::printf("OK\n");
    return 0;
}
