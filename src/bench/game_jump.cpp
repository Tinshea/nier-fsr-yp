#include "bench/game_jump.h"

#include <windows.h>
#include <xinput.h>

#include <cmath>
#include <cstring>
#include <map>
#include <fstream>
#include <memory>
#include <sstream>

#include "bench/input_block.h"
#include "bench/camera_path.h"
#include "bench/camera_trace.h"
#include "bench/actors.h"
#include "bench/choreography.h"
#include "bench/driver.h"
#include "bench/fight.h"
#include "bench/game_camera.h"
#include "bench/game_state.h"
#include "bench/metrics.h"
#include "bench/player_bot.h"
#include "bench/tape.h"
#include "bench/scene.h"
#include "diag/log.h"
#include "diag/file_watch.h"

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

// The body of the game's jump takes its fade: {kind, colour, frames, ...}. jump() asks for 120 frames (2 s); the
// benchmark covers the loading itself, so it asks for one.
using Jump = void (*)(void* manager, uint32_t phase, const char* subphase, const uint32_t* fade);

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

bool run(const Request& request) {
    auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"));
    if (!game) {
        diag::log("bench: jump refused: game.bin is not loaded");
        return false;
    }
    if (std::memcmp(game + kJump, kJumpBytes, sizeof kJumpBytes) != 0 ||
        std::memcmp(game + kJumpBody, kBodyBytes, sizeof kBodyBytes) != 0) {
        diag::log("bench: jump refused: the game's code is not the one expected (another game version?)");
        return false;
    }
    const auto screen = bench::game_state::screen().screen();
    if (screen != bench::Screen::World && screen != bench::Screen::Title) {
        diag::log("bench: jump refused: the game must be in the world or on the title (screen: %s)",
                  bench::screen_name(screen));
        return false;
    }
    if (!known(game, request)) {
        diag::log("bench: jump refused: phase 0x%x has no subphase \"%s\"", request.phase, request.subphase.c_str());
        return false;
    }
    no_damage(game, true);  // a place may start in the middle of a fight
    diag::log("bench: jump to phase 0x%x \"%s\" (thread %lu)", request.phase, request.subphase.c_str(),
              GetCurrentThreadId());
    const uint32_t fade[6] = {0, 0, 1, 0, 0, 0};
    reinterpret_cast<Jump>(game + kJumpBody)(game + kManager, request.phase, request.subphase.c_str(), fade);
    diag::log("bench: jump called");
    return true;
}

bool g_choreography = false;  // we started the driver

void trim(std::string& name) {
    while (!name.empty() && std::strchr(" \r\n", name.back())) {
        name.pop_back();
    }
}

// <plugins>/nier_fsr_bench/<folder>/<name>.toml. False (and a log line) if the name or file is refused.
bool read_bench_file(const char* folder, const std::string& name, std::string& out) {
    if (!bench::valid_id(name)) {
        diag::log("bench: %s name refused", folder);
        return false;
    }
    const std::string sub = std::string("nier_fsr_bench\\") + folder + "\\" + name + ".toml";
    std::ifstream file((diag::directory() + std::wstring(sub.begin(), sub.end())).c_str(), std::ios::binary);
    if (!file) {
        diag::log("bench: %s \"%s\" not found", folder, name.c_str());
        return false;
    }
    std::stringstream text;
    text << file.rdbuf();
    out = text.str();
    return true;
}

bool load_camera(const std::string& name, CameraPath& out) {
    std::string text, error;
    if (!read_bench_file("paths", name, text)) {
        return false;
    }
    if (!parse_camera_path(text, out, error)) {
        diag::log("bench: camera path \"%s\" not used: %s", name.c_str(), error.c_str());
        return false;
    }
    return true;
}

void end_choreography(const char* why) {
    if (!g_choreography) {
        return;
    }
    g_choreography = false;
    driver::stop();  // releases the keys
    game_camera::stop();
    diag::log("bench: choreography %s", why);
}

// "choreo off" or "choreo <name>": nier_fsr_bench/choreographies/<name>.toml, with its camera path.
void choreography_command(std::string name) {
    trim(name);
    if (name == "off") {
        end_choreography("stopped on request");
        return;
    }
    if (g_choreography || driver::running()) {
        diag::log("bench: choreography refused: inputs are already being played");
        return;
    }
    const auto screen = bench::game_state::screen().screen();
    if (screen != bench::Screen::World) {
        diag::log("bench: choreography refused: the game must be in the world (screen: %s)", bench::screen_name(screen));
        return;
    }
    std::string text, error;
    Choreography choreography;
    if (!read_bench_file("choreographies", name, text)) {
        return;
    }
    if (!parse_choreography(text, choreography, error)) {
        diag::log("bench: choreography \"%s\" not used: %s", name.c_str(), error.c_str());
        return;
    }
    CameraPath camera;
    if (!choreography.camera.empty() && !load_camera(choreography.camera, camera)) {
        return;
    }
    driver::set_window(metrics::window());
    if (!driver::start()) {
        diag::log("bench: choreography refused: inputs cannot be watched");
        return;
    }
    g_choreography = true;
    diag::log("bench: choreography \"%s\" starts (%.1f s)", name.c_str(), choreography.duration_s);
    if (!choreography.camera.empty()) {
        game_camera::play(camera);
    }
    driver::queue(choreography.actions);
}

// At each Present: a choreography ends when its inputs are done, or at once if the player acts or leaves the game.
void watch_choreography() {
    if (!g_choreography) {
        return;
    }
    if (driver::user_input() || driver::focus_lost()) {
        end_choreography("interrupted");
    } else if (!driver::busy()) {
        g_choreography = false;
        driver::stop();  // the camera path ends by itself
        diag::log("bench: choreography done");
    }
}

// The fights are seen by a camera turning around 2B.
CameraPath fight_orbit(double seconds) { return orbit_path(seconds, 18, 7.0f, 2.8f); }

std::unique_ptr<FightPilot> g_fight;
std::unique_ptr<BotPilot> g_bot;  // used instead of g_fight when the game can be handed 2B
long long g_fight_start = 0;
unsigned g_fight_ticks = 0, g_fight_blind = 0;
bool g_fight_owns_driver = false;  // started from jump.txt: we start and stop the driver and watch the player

double fight_seconds() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart - g_fight_start) / static_cast<double>(f.QuadPart);
}

void end_fight(const char* why) {
    if (!g_fight && !g_bot) {
        return;
    }
    if (g_fight) {
        for (const Action& a : g_fight->release_all()) {
            driver::send(a);
        }
        diag::log("bench: fight %s after %.1f s: %zu phrases, %u frames without 2B", why, fight_seconds(),
                  g_fight->phrases_started(), g_fight_blind);
        g_fight.reset();
    } else {
        player_bot::release();
        g_bot.reset();
        game_camera::stop();
        diag::log("bench: bot %s after %.1f s, %u frames without 2B", why, fight_seconds(), g_fight_blind);
    }
    if (g_fight_owns_driver) {
        driver::stop();
    }
}

// "fight off" or "fight <name>": nier_fsr_bench/fights/<name>.toml (fight.h), with the game's own camera.
void fight_command(std::string name, bool own_driver) {
    trim(name);
    if (name == "off") {
        end_fight("stopped on request");
        return;
    }
    if (g_fight || g_bot || g_choreography || (own_driver && driver::running())) {
        diag::log("bench: fight refused: inputs are already being played");
        return;
    }
    const auto screen = bench::game_state::screen().screen();
    if (screen != bench::Screen::World) {
        diag::log("bench: fight refused: the game must be in the world (screen: %s)", bench::screen_name(screen));
        return;
    }
    std::string text, error;
    Fight fight;
    if (!read_bench_file("fights", name, text)) {
        return;
    }
    if (!parse_fight(text, fight, error)) {
        diag::log("bench: fight \"%s\" not used: %s", name.c_str(), error.c_str());
        return;
    }
    if (!game_camera::object()) {
        return;
    }
    if (own_driver) {
        driver::set_window(metrics::window());
        if (!driver::start()) {
            diag::log("bench: fight refused: inputs cannot be watched");
            return;
        }
    }
    g_fight_owns_driver = own_driver;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    g_fight_start = t.QuadPart;
    g_fight_ticks = g_fight_blind = 0;
    diag::log("bench: fight \"%s\" starts (%.0f s)", name.c_str(), fight.duration_s);
    if (player_bot::available()) {
        g_bot = std::make_unique<BotPilot>(BotPilot::fighter(fight));
    } else {
        g_fight = std::make_unique<FightPilot>(std::move(fight));  // our own inputs
    }
}

// 2B is the android closest to the point the game's camera looks at. Returns false if she is not found; `player` is
// her object, 0 if she is not of the class the bot knows.
bool find_player(const unsigned char* camera, FightView& view, uintptr_t& player) {
    float position[3], target[3], aim[3];
    std::memcpy(position, camera + 0x10, sizeof position);
    std::memcpy(target, camera + 0x20, sizeof target);
    std::memcpy(aim, camera + 0x100, sizeof aim);
    // 2B and 9S can both be near: the one chosen last is kept while it stays under the camera's point.
    static uint64_t chosen = 0;
    float nearest = 100;  // squared, on the ground: 2B is right under the point the camera looks at
    bool found = false;
    player = 0;
    for (const actors::Actor& a : actors::read()) {
        if (a.enemy) {
            view.enemies.push_back({a.id, {a.position[0], a.position[1], a.position[2]}, a.health});
            continue;
        }
        const float dx = a.position[0] - aim[0], dy = a.position[1] - aim[1], dz = a.position[2] - aim[2];
        const float d = dx * dx + dz * dz;
        const bool kept = a.id == chosen && d < 4;
        if ((kept || d < nearest) && dy * dy < 100) {
            nearest = kept ? -1.0f : d;
            found = true;
            player = a.pl0000 ? static_cast<uintptr_t>(a.id) : 0;
            std::memcpy(view.self, a.position, sizeof view.self);
        }
    }
    chosen = player;
    for (int i = 0; i < 3; ++i) {
        view.camera_forward[i] = target[i] - position[i];
    }
    return found;
}

void drive_fight() {
    if (!g_fight && !g_bot) {
        return;
    }
    if (g_fight_owns_driver && (driver::user_input() || driver::focus_lost())) {
        end_fight("interrupted");
        return;
    }
    const unsigned char* camera = game_camera::object();
    if (!camera) {
        end_fight("stopped: no game camera");
        return;
    }
    FightView view;
    uintptr_t player = 0;
    if (!find_player(camera, view, player)) {
        ++g_fight_blind;
        return;
    }
    if (g_bot) {
        if (!player) {
            ++g_fight_blind;
            return;
        }
        const BotOrder order = g_bot->tick(fight_seconds(), view);
        if (order.over) {
            end_fight("over");
            return;
        }
        player_bot::drive(player, order.run ? order.target : nullptr, order.walk);
        driver::turn(order.mouse_dx);
        if (++g_fight_ticks % 300 == 0) {
            float flat = -1, height = 0;
            for (const FightEnemy& e : view.enemies) {
                const float d = std::hypot(e.position[0] - view.self[0], e.position[2] - view.self[2]);
                if (flat < 0 || d < flat) {
                    flat = d;
                    height = e.position[1] - view.self[1];
                }
            }
            diag::log("bench: bot: %zu enemies, nearest %.1f m (height %+.1f), %s, 2B at %.1f %.1f %.1f",
                      view.enemies.size(), flat, height, !order.run ? "standing" : order.walk ? "walking" : "running", view.self[0], view.self[1],
                      view.self[2]);
        }
        return;
    }
    const FightInput input = g_fight->tick(fight_seconds(), view);
    for (const Action& a : input.keys) {
        driver::send(a);
    }
    driver::turn(input.mouse_dx);
    if (++g_fight_ticks % 600 == 0) {
        diag::log("bench: fight: %zu enemies, %zu phrases so far", view.enemies.size(), g_fight->phrases_started());
    }
    if (input.over) {
        end_fight("over");
    }
}

// --- recordings (tape.h) ------------------------------------------------------------------------------------------

std::unique_ptr<TapePilot> g_replay;
bool g_replay_fight = false;
bool g_flight = false;
unsigned g_replay_ticks = 0;
std::string g_record_scene;  // not empty: recording
Tape g_tape;
long long g_tape_start = 0;

double since(long long start) {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart - start) / static_cast<double>(f.QuadPart);
}

long long tick_now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

std::wstring tape_path(const std::string& scene) {
    return diag::directory() + L"nier_fsr_bench\\recordings\\" + std::wstring(scene.begin(), scene.end()) + L".tape";
}

void read_controls(Sample& s) {
    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    static const auto get_state = [] {
        const HMODULE xinput = LoadLibraryW(L"xinput1_4.dll");
        return xinput ? reinterpret_cast<GetState>(GetProcAddress(xinput, "XInputGetState")) : nullptr;
    }();
    for (DWORD pad = 0; get_state && pad < 4; ++pad) {
        XINPUT_STATE state{};
        if (get_state(pad, &state) == ERROR_SUCCESS) {
            s.pad = state.Gamepad.wButtons;
            s.rt = state.Gamepad.bRightTrigger;
            s.stick_x = state.Gamepad.sThumbLX;
            s.stick_y = state.Gamepad.sThumbLY;
            break;
        }
    }
    const auto down = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
    if (down(VK_LBUTTON)) s.keys |= kKeyLight;
    if (down(VK_RBUTTON)) s.keys |= kKeyHeavy;
    if (down(VK_SPACE)) s.keys |= kKeyJump;
    if (down(VK_SHIFT)) s.keys |= kKeyFire;
    if (down('Q')) s.keys |= kKeyLock;
    if (down(VK_MENU) && down(VK_UP)) s.keys |= kKeySwitch;
}

void record_tape() {
    const unsigned char* camera = g_record_scene.empty() ? nullptr : game_camera::object();
    if (!camera) {
        return;
    }
    const double t = since(g_tape_start);
    if ((!g_tape.samples.empty() && t - g_tape.samples.back().t < 1.0 / 40) || g_tape.samples.size() >= 20000) {
        return;
    }
    FightView view;
    uintptr_t player = 0;
    if (!find_player(camera, view, player)) {
        return;
    }
    Sample s;
    s.t = t;
    std::memcpy(s.player, view.self, sizeof s.player);
    std::memcpy(s.eye, camera + 0x10, sizeof s.eye);
    std::memcpy(s.look, camera + 0x20, sizeof s.look);
    read_controls(s);
    g_tape.samples.push_back(s);
}

void write_record() {
    if (g_record_scene.empty()) {
        return;
    }
    CreateDirectoryW((diag::directory() + L"nier_fsr_bench\\recordings").c_str(), nullptr);
    std::ofstream file(tape_path(g_record_scene), std::ios::binary);
    file << write_tape(g_tape);
    file.close();
    diag::log("bench: recording \"%s\": %zu samples, %.1f s, %s", g_record_scene.c_str(), g_tape.samples.size(),
              g_tape.duration(), file ? "written" : "NOT written");
    g_record_scene.clear();
}

void end_replay() {
    if (!g_replay) {
        return;
    }
    for (const Action& a : g_replay->release_all()) {
        driver::send(a);
    }
    g_replay.reset();
    input_block::feed(false);
    player_bot::release();
    game_camera::stop();
    diag::log("bench: replay ended after %.1f s", since(g_tape_start));
}

void drive_flight() {
    if (!g_flight) {
        return;
    }
    const TapeOrder order = flight_order(since(g_tape_start));
    input_block::feed(true, order.buttons, static_cast<BYTE>(order.rt), static_cast<SHORT>(order.stick_x),
                      static_cast<SHORT>(order.stick_y));
}

void drive_replay() {
    const unsigned char* camera = g_replay ? game_camera::object() : nullptr;
    if (!camera) {
        return;
    }
    FightView view;
    uintptr_t player = 0;
    if (!find_player(camera, view, player) || !player) {
        return;
    }
    const TapeOrder order = g_replay->tick(since(g_tape_start), view.self, view.camera_forward);
    for (const Action& a : order.keys) {
        driver::send(a);
    }
    if (order.over) {
        end_replay();
        return;
    }
    input_block::feed(true, order.buttons, static_cast<BYTE>(order.rt), static_cast<SHORT>(order.stick_x),
                      static_cast<SHORT>(order.stick_y));
    if (g_replay_fight) {
        player_bot::drive(player, nullptr, false);  // the game's auto chips attack on top of the player's buttons
    }
    if (++g_replay_ticks % 120 == 0) {
        diag::log("bench: replay: 2B is %.1f m from where the player was; stick %d %d, buttons %x, trigger %d",
                  order.off, order.stick_x, order.stick_y, order.buttons, order.rt);
    }
}

// "camera off", "camera probe", or "camera <name>": the path <plugins>/nier_fsr_bench/paths/<name>.toml.
void camera_command(std::string name) {
    trim(name);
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
    CameraPath camera;
    if (load_camera(name, camera)) {
        game_camera::play(camera);
    }
}

}  // namespace

bool go(const Request& request) { return run(request); }

void set_no_damage(bool on) {
    if (auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"))) {
        no_damage(game, on);
    }
}

bool start_fight(const std::string& name) {
    fight_command(name, false);
    if (g_bot) {
        game_camera::play(fight_orbit(300));
    }
    return g_fight != nullptr || g_bot != nullptr;
}

bool start_stroll() {
    if (g_fight || g_bot || !game_camera::object() || !player_bot::available()) {
        return false;
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    g_fight_start = t.QuadPart;
    g_fight_owns_driver = false;
    g_fight_ticks = g_fight_blind = 0;
    g_bot = std::make_unique<BotPilot>(BotPilot::stroller());
    return true;
}

void start_record(const std::string& scene) {
    g_record_scene = scene;
    g_tape = Tape{};
    g_tape_start = tick_now();
    diag::log("bench: recording \"%s\" starts", scene.c_str());
}

void start_flight() {
    g_flight = true;
    g_tape_start = tick_now();
    diag::log("bench: the flight unit is played");
}

// Recordings read and parsed before the run (preload_replay): reading one when its act starts held the Present
// thread up to 75 ms inside the measured segment (b4_s38, stall sampler).
std::map<std::string, Tape> g_tapes;

bool read_tape(const std::string& scene, Tape& tape) {
    std::ifstream file(tape_path(scene), std::ios::binary);
    if (!file) {
        return false;
    }
    std::stringstream text;
    text << file.rdbuf();
    return parse_tape(text.str(), tape);
}

void preload_replay(const std::string& scene) {
    Tape tape;
    if (read_tape(scene, tape)) {
        g_tapes[scene] = std::move(tape);
    } else {
        g_tapes.erase(scene);
    }
}

bool start_replay(const std::string& scene, bool orbit) {
    Tape tape;
    const auto cached = g_tapes.find(scene);
    if (cached != g_tapes.end()) {
        tape = cached->second;
    } else if (!read_tape(scene, tape)) {
        return false;
    }
    if (!player_bot::available() ||
        !game_camera::play(orbit ? fight_orbit(tape.duration()) : camera_of(tape))) {
        return false;
    }
    g_tape_start = tick_now();
    g_replay_fight = orbit;
    diag::log("bench: replay \"%s\": %zu samples, %.1f s", scene.c_str(), tape.samples.size(), tape.duration());
    g_replay = std::make_unique<TapePilot>(std::move(tape));
    return true;
}

void stop_act() {
    if (g_flight) {
        g_flight = false;
        input_block::feed(false);
    }
    end_fight("stopped by the benchmark");
    end_replay();
    write_record();
}

void drop_record() { g_record_scene.clear(); }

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
        watch_choreography();
        drive_fight();
        drive_replay();
        drive_flight();
        record_tape();
    }
    if (++g_presents % kCheckEvery != 0 || GetCurrentThreadId() != g_thread) {
        return;
    }
    const std::wstring path = diag::directory() + L"nier_fsr_bench\\jump.txt";
    if (!diag::file_watch::exists(path)) {
        return;
    }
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
    if (std::strncmp(text, "fight ", 6) == 0) {
        fight_command(text + 6, true);
        return;
    }
    if (std::strncmp(text, "choreo ", 7) == 0) {
        choreography_command(text + 7);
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
