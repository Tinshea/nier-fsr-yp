#include "bench/game_camera.h"

#include <windows.h>
#include <intrin.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "diag/log.h"

namespace bench::game_camera {
namespace {

constexpr uintptr_t kCamera = 0x1020bb0;    // cCameraGame, static
constexpr uintptr_t kVtable = 0xca7978;
constexpr uintptr_t kSetView = 0x1842a0;    // cCameraBase setter (camera, position, target, up), four floats each
constexpr uintptr_t kBuildView = 0x184440;  // what the setter ends with: matrices from +0x10, +0x20, +0x30
constexpr size_t kPosition = 0x10;
constexpr size_t kTarget = 0x20;
constexpr size_t kUp = 0x30;
constexpr size_t kGameEye = 0xf0;           // the game camera's own state, which we never write
constexpr size_t kGameTarget = 0x100;       // the point it looks at, near 2B

// The whole setter: three copies and a jump to kBuildView, then padding. We replace its first 16 bytes with a jump
// to a function that does the same, with our values while a path plays.
constexpr uint8_t kSetViewBytes[] = {0x0f, 0x10, 0x02, 0x0f, 0x11, 0x41, 0x10, 0x41, 0x0f, 0x10, 0x08, 0x0f,
                                     0x11, 0x49, 0x20, 0x41, 0x0f, 0x10, 0x01, 0x0f, 0x11, 0x41, 0x30, 0xe9};

using BuildView = uint64_t (*)(void* camera);

std::mutex g_mutex;
uint8_t* g_game = nullptr;  // set once the setter is replaced
CameraPath g_path;
bool g_playing = false;
long long g_start = 0;      // QPC at the first driven update, 0: not started
unsigned g_updates = 0;

long long now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

double seconds_since(long long start) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return static_cast<double>(now() - start) / static_cast<double>(f.QuadPart);
}

// Our position and target for this moment. False: no path, the game's values go through.
bool imposed(const uint8_t* camera, float position[4], float target[4]) {
    const std::lock_guard lock(g_mutex);
    if (!g_playing) {
        return false;
    }
    if (!g_start) {
        g_start = now();
    }
    const double t = seconds_since(g_start);
    if (t > g_path.duration()) {
        g_playing = false;
        diag::log("bench: camera path ended (%u views imposed), camera given back", g_updates);
        return false;
    }
    g_path.at(t, position, target);
    if (g_path.follow) {
        float anchor[3];
        std::memcpy(anchor, camera + kGameTarget, sizeof anchor);
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(anchor[axis])) {
                g_playing = false;
                diag::log("bench: camera path stopped: the game's target is not a number");
                return false;
            }
            position[axis] += anchor[axis];
            target[axis] += anchor[axis];
        }
    }
    ++g_updates;
    return true;
}

// Replaces the game's setter.
uint64_t set_view(uint8_t* camera, const float* position, const float* target, const float* up) {
    alignas(16) float our_position[4] = {0, 0, 0, 1};
    alignas(16) float our_target[4] = {0, 0, 0, 1};
    alignas(16) static const float kStraightUp[4] = {0, 1, 0, 1};
    if (camera == g_game + kCamera && imposed(camera, our_position, our_target)) {
        position = our_position;
        target = our_target;
        up = kStraightUp;
    }
    std::memcpy(camera + kPosition, position, 16);
    std::memcpy(camera + kTarget, target, 16);
    std::memcpy(camera + kUp, up, 16);
    return reinterpret_cast<BuildView>(g_game + kBuildView)(camera);
}

// The module and camera are the expected ones. Null with a log line otherwise.
uint8_t* checked_game() {
    auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"));
    if (!game || *reinterpret_cast<uint8_t**>(game + kCamera) != game + kVtable) {
        diag::log("bench: camera refused: the game's camera is not the one expected (another game version?)");
        return nullptr;
    }
    return game;
}

// Writes `jmp [rip+0]; address` over the start of the setter, sixteen aligned bytes in one atomic write.
bool install() {
    if (g_game) {
        return true;
    }
    uint8_t* game = checked_game();
    if (!game) {
        return false;
    }
    uint8_t* setter = game + kSetView;
    if (std::memcmp(setter, kSetViewBytes, sizeof kSetViewBytes) != 0) {
        diag::log("bench: camera refused: the camera setter is not the expected code (changed by another module?)");
        return false;
    }
    alignas(16) uint8_t patch[16];
    std::memcpy(patch, setter, sizeof patch);
    const uint8_t jump[6] = {0xff, 0x25, 0, 0, 0, 0};
    const auto address = reinterpret_cast<uint64_t>(&set_view);
    std::memcpy(patch, jump, sizeof jump);
    std::memcpy(patch + sizeof jump, &address, sizeof address);

    DWORD protection = 0;
    if (!VirtualProtect(setter, sizeof patch, PAGE_EXECUTE_READWRITE, &protection)) {
        diag::log("bench: camera refused: the game's code cannot be written (error %lu)", GetLastError());
        return false;
    }
    g_game = game;  // before the jump can be taken
    alignas(16) long long expected[2];
    long long wanted[2];
    std::memcpy(expected, setter, sizeof expected);
    std::memcpy(wanted, patch, sizeof wanted);
    const bool done = _InterlockedCompareExchange128(reinterpret_cast<volatile long long*>(setter), wanted[1],
                                                     wanted[0], expected) != 0;
    VirtualProtect(setter, sizeof patch, protection, &protection);
    FlushInstructionCache(GetCurrentProcess(), setter, sizeof patch);
    if (!done) {
        g_game = nullptr;
        diag::log("bench: camera refused: the setter changed while being replaced");
        return false;
    }
    diag::log("bench: camera setter replaced");
    return true;
}

}  // namespace

bool play(const CameraPath& path) {
    if (path.keys.size() < 2 || !install()) {
        return false;
    }
    const std::lock_guard lock(g_mutex);
    g_path = path;
    g_playing = true;
    g_start = 0;
    g_updates = 0;
    diag::log("bench: camera path starts (%zu keys, %.1f s, %s)", path.keys.size(), path.duration(),
              path.follow ? "follow" : "world");
    return true;
}

void stop() {
    const std::lock_guard lock(g_mutex);
    if (g_playing) {
        g_playing = false;
        diag::log("bench: camera given back (%u views imposed)", g_updates);
    }
}

const unsigned char* object() {
    const uint8_t* game = checked_game();
    return game ? game + kCamera : nullptr;
}

void probe() {
    const uint8_t* game = checked_game();
    if (!game) {
        return;
    }
    float position[3], target[3], up[3], eye[3], aim[3];
    std::memcpy(position, game + kCamera + kPosition, sizeof position);
    std::memcpy(target, game + kCamera + kTarget, sizeof target);
    std::memcpy(up, game + kCamera + kUp, sizeof up);
    std::memcpy(eye, game + kCamera + kGameEye, sizeof eye);
    std::memcpy(aim, game + kCamera + kGameTarget, sizeof aim);
    diag::log("bench: camera at %.2f %.2f %.2f, looks at %.2f %.2f %.2f, up %.2f %.2f %.2f", position[0], position[1],
              position[2], target[0], target[1], target[2], up[0], up[1], up[2]);
    diag::log("bench: the game's own camera: at %.2f %.2f %.2f, looks at %.2f %.2f %.2f", eye[0], eye[1], eye[2], aim[0],
              aim[1], aim[2]);
}

}  // namespace bench::game_camera
