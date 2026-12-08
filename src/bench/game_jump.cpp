#include "bench/game_jump.h"

#include <windows.h>

#include <cstring>
#include <fstream>
#include <sstream>

#include "bench/camera_path.h"
#include "bench/camera_trace.h"
#include "bench/game_camera.h"
#include "bench/game_state.h"
#include "bench/scene.h"
#include "diag/log.h"

namespace bench::game_jump {

namespace {

constexpr uintptr_t kJump = 0x7613e0;        // jump(manager, phase, subphase): default fade, then 0x7614a0
constexpr uintptr_t kJumpBody = 0x7614a0;
constexpr uintptr_t kManager = 0x102a360;
constexpr uintptr_t kPhaseCount = 0x13ece24;
constexpr uintptr_t kPhaseEntries = 0x13ece38;
constexpr size_t kEntrySize = 0x20;          // u32 phase, ..., +0x10 subphases, +0x18 count
constexpr size_t kSubphaseSize = 56;         // char[0x28] name, u32 hash, u32, u64
constexpr size_t kNameSize = 0x28;
constexpr unsigned kCheckEvery = 30;         // Presents between two looks at jump.txt

// The game's own debug flag DBG_PLAYER_NO_DAMAGE (its flag menu toggles this bit): category 0 of its flag arrays,
// bit 0x30, so the second dword, mask 0x80000000 >> 16. The damage code tests it (for example at +0x471558).
constexpr uintptr_t kFlagArrayPointer = 0xf72728;
constexpr uintptr_t kFlagArray = 0x1029b80;
constexpr uintptr_t kNoDamageTest = 0x471558;  // test dword [flags + 4], 0x8000
constexpr LONG kNoDamageMask = 0x8000;

constexpr uint8_t kJumpBytes[] = {0x48, 0x83, 0xec, 0x48, 0x33, 0xc0, 0x48, 0xc7, 0x44, 0x24, 0x28, 0x78,
                                  0x00, 0x00, 0x00, 0x4c, 0x8d, 0x4c, 0x24, 0x20, 0x48, 0x89, 0x44, 0x24};
constexpr uint8_t kBodyBytes[] = {0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec,
                                  0x68, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x05, 0x41, 0x37, 0x81, 0x00, 0x48};

using Jump = void (*)(void* manager, uint32_t phase, const char* subphase);

DWORD g_thread = 0;  // the Present thread seen first
unsigned g_presents = 0;

// The subphase must be in the game's own table: an unknown name is never passed to the game.
bool known(const uint8_t* game, const Request& request) {
    const auto count = *reinterpret_cast<const uint32_t*>(game + kPhaseCount);
    const auto* entries = *reinterpret_cast<const uint8_t* const*>(game + kPhaseEntries);
    if (!entries || count == 0 || count > 1000) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* entry = entries + i * kEntrySize;
        if (*reinterpret_cast<const uint32_t*>(entry) != request.phase) {
            continue;
        }
        const auto* names = *reinterpret_cast<const char* const*>(entry + 0x10);
        const auto total = *reinterpret_cast<const uint32_t*>(entry + 0x18);
        for (uint32_t n = 0; names && n < total && total < 4000; ++n) {
            const char* name = names + n * kSubphaseSize;
            if (strnlen(name, kNameSize) == request.subphase.size() &&
                std::memcmp(name, request.subphase.data(), request.subphase.size()) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool no_damage(uint8_t* game, bool on) {
    const uint8_t* test = game + kNoDamageTest;
    const bool expected = test[0] == 0xf7 && test[1] == 0x05 && test[6] == 0x00 && test[7] == 0x80 && test[8] == 0 &&
                          test[9] == 0 &&
                          *reinterpret_cast<uint8_t**>(game + kFlagArrayPointer) == game + kFlagArray;
    if (!expected) {
        diag::log("bench: no-damage refused: the game's code is not the one expected");
        return false;
    }
    auto* word = reinterpret_cast<volatile LONG*>(game + kFlagArray + 4);
    const LONG before = on ? InterlockedOr(word, kNoDamageMask) : InterlockedAnd(word, ~kNoDamageMask);
    diag::log("bench: no damage %s (flag word was 0x%08lx)", on ? "on" : "off", before);
    return true;
}

void run(const Request& request) {
    auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"));
    if (!game) {
        diag::log("bench: jump refused: game.bin is not loaded");
        return;
    }
    if (std::memcmp(game + kJump, kJumpBytes, sizeof kJumpBytes) != 0 ||
        std::memcmp(game + kJumpBody, kBodyBytes, sizeof kBodyBytes) != 0) {
        diag::log("bench: jump refused: the game's code is not the one expected (another game version?)");
        return;
    }
    const auto screen = bench::game_state::screen().screen();
    if (screen != bench::Screen::World) {
        diag::log("bench: jump refused: the game must be in the world (screen: %s)", bench::screen_name(screen));
        return;
    }
    if (!known(game, request)) {
        diag::log("bench: jump refused: phase 0x%x has no subphase \"%s\"", request.phase, request.subphase.c_str());
        return;
    }
    no_damage(game, true);  // a place may start in the middle of a fight
    diag::log("bench: jump to phase 0x%x \"%s\" (thread %lu)", request.phase, request.subphase.c_str(),
              GetCurrentThreadId());
    reinterpret_cast<Jump>(game + kJump)(game + kManager, request.phase, request.subphase.c_str());
    diag::log("bench: jump called");
}

// "camera off", "camera probe", or "camera <name>": the path <plugins>/nier_fsr_bench/paths/<name>.toml.
void camera_command(std::string name) {
    while (!name.empty() && std::strchr(" \r\n", name.back())) {
        name.pop_back();
    }
    if (name == "off") {
        game_camera::stop();
        return;
    }
    if (name == "probe") {
        game_camera::probe();
        return;
    }
    if (name == "trace") {
        if (const uint8_t* camera = game_camera::object()) {
            camera_trace::start(camera);
        }
        return;
    }
    if (!bench::valid_id(name)) {
        diag::log("bench: camera path name refused");
        return;
    }
    const std::wstring path = diag::directory() + L"nier_fsr_bench\\paths\\" +std::wstring(name.begin(), name.end()) +
                              L".toml";
    std::ifstream file(path.c_str(), std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    CameraPath camera;
    std::string error;
    if (!file || !parse_camera_path(text.str(), camera, error)) {
        diag::log("bench: camera path \"%s\" not used: %s", name.c_str(), file ? error.c_str() : "file not found");
        return;
    }
    game_camera::play(camera);
}

}  // namespace

bool parse(const std::string& text, Request& out) {
    unsigned phase = 0;
    char name[kNameSize] = {};
    if (sscanf_s(text.c_str(), "%x %39s", &phase, name, static_cast<unsigned>(sizeof name)) != 2 || phase > 0xffff) {
        return false;
    }
    out.phase = phase;
    out.subphase = name;
    return true;
}

void on_present() {
    if (g_thread == 0) {
        g_thread = GetCurrentThreadId();
    }
    if (GetCurrentThreadId() == g_thread) {
        camera_trace::on_present();
    }
    if (++g_presents % kCheckEvery != 0 || GetCurrentThreadId() != g_thread) {
        return;
    }
    const std::wstring path = diag::directory() + L"nier_fsr_bench\\jump.txt";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    char text[128] = {};
    DWORD read = 0;
    ReadFile(file, text, sizeof text - 1, &read, nullptr);
    CloseHandle(file);
    if (!DeleteFileW(path.c_str())) {
        return;  // never act twice on the same file
    }
    if (std::strncmp(text, "nodamage ", 9) == 0) {
        if (auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"))) {
            no_damage(game, text[9] != '0');
        }
        return;
    }
    if (std::strncmp(text, "camera ", 7) == 0) {
        camera_command(text + 7);
        return;
    }
    Request request;
    if (!parse(text, request)) {
        diag::log("bench: jump.txt not understood (expected \"<phase in hex> <subphase>\")");
        return;
    }
    run(request);
}

}  // namespace bench::game_jump
