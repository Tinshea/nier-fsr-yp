#include "bench/controller.h"

#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bench/driver.h"
#include "bench/game_jump.h"
#include "bench/game_state.h"
#include "bench/json.h"
#include "bench/keep_awake.h"
#include "bench/metrics.h"
#include "bench/run_safety.h"
#include "bench/scene.h"
#include "bench/system_info.h"
#include "diag/log.h"

namespace bench::controller {
namespace {

constexpr wchar_t kDedicated[] = L"SlotData_2.dat";
constexpr double kPi = 3.14159265358979323846;

// --- small helpers ------------------------------------------------------------------------------------------------

std::wstring wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string read_file(const std::wstring& path, bool& ok) {
    std::string text;
    FILE* f = nullptr;
    ok = _wfopen_s(&f, path.c_str(), L"rb") == 0 && f;
    if (ok) {
        char buffer[4096];
        size_t n;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) {
            text.append(buffer, n);
        }
        std::fclose(f);
    }
    return text;
}

std::wstring saves_dir() {
    PWSTR docs = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
        out = std::wstring(docs) + L"\\My Games\\NieR_Automata";
    }
    CoTaskMemFree(docs);
    return out;
}

std::string now_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &t);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S", &local);
    return text;
}

double yaw_deg(const float f[3]) { return std::atan2(f[2], f[0]) * 180.0 / kPi; }
double pitch_deg(const float f[3]) { return std::asin(std::fmax(-1.0f, std::fmin(1.0f, f[1]))) * 180.0 / kPi; }
double wrap_deg(double a) { return std::fmod(std::fmod(a + 180.0, 360.0) + 360.0, 360.0) - 180.0; }

std::vector<Action> actions(const char* text) {
    std::vector<Action> out;
    std::string error;
    parse_actions(text, out, error);  // fixed texts below, tested
    return out;
}

// --- menu paths (observed in B2) ----------------------------------------------------------------------------------

enum class Check {
    None,
    Title,        // still on the title backdrop
    PauseOpened,  // the pause menu opened: the map (camera cut far away) or no scene
    NoScene,      // pause SYSTEM page and its dialog: nothing rendered
    Tutorial,     // a tutorial message over the pause menu is dismissed (looked for on screen)
    TitleRow,     // "Return to Title Screen" is highlighted in the list without "Network"; else one more "down"
    TitleRowLow,  // it is highlighted in the list with "Network"
};

struct NavStep {
    const char* keys;
    int settle_ms;  // after the keys, before the check (menus ignore keys while they animate, about 3 s)
    Check check;
};

// From "Press Any Button" (after boot or after returning to the title). Load Game remembers its cursor while the game
// runs: on the first slot after boot, on the slot loaded last afterwards (B2: an "up" from the third slot reached
// the empty second one). The list wraps over its three slots. The confirmation defaults to No.
constexpr NavStep kLoadPath[] = {
    {"tap enter", 4000, Check::Title},  // Press Any Button -> main menu (cursor on Continue)
    {"tap enter", 4000, Check::Title},  // Continue -> Load Game
    {"tap up", 1200, Check::Title},     // cursor -> third slot (replaced by cursor_keys())
    {"tap enter", 2000, Check::Title},  // "Load this save file?" (No)
    {"tap left", 1000, Check::Title},   // Yes
    {"tap enter", 4500, Check::Title},  // Start Menu (cursor on Start Game)
    {"tap enter", 0, Check::None},      // Start Game: loading follows
};

// Where the Load Game cursor is: 0, 1, 2 for the slots, -1 unknown.
int g_slot_cursor = 0;
constexpr int kDedicatedIndex = 2;
// The player loaded a save by hand: the cursor is on the slot they used (resolve_manual_load).
bool g_manual_load = false;

// The player's slot is the only filled one of the first two; with both filled it cannot be known (-1). The third slot
// is the benchmark's. A wrong guess loads the wrong save: the spawn check stops the run, and loading never writes.
int manual_cursor(const std::wstring& saves) {
    const auto filled = [&](const wchar_t* name) {
        return GetFileAttributesW((saves + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    const bool first = filled(L"SlotData_0.dat");
    const bool second = filled(L"SlotData_1.dat");
    return first == second ? -1 : first ? 0 : 1;
}

constexpr const char* kUnknownCursor =
    "a save was loaded by hand and the first two slots are both used: restart the game, then run the benchmark";

const char* cursor_keys() {
    switch (g_slot_cursor) {
        case kDedicatedIndex: return "sleep 100";
        case 0: return "tap up";
        case 1: return "tap down";
    }
    return nullptr;
}

// From the world. The pause menu always opens on MAP; one step left wraps to SYSTEM, which renders no scene. Its list
// has seven entries, or eight with "Network" (it depends on the data of the last game loaded), and wraps: a blind key
// count could confirm "Exit Game". So the highlighted line is looked at on screen before Enter. Over a game that was
// never loaded (a benchmark started from the title), the first pause menu also shows a tutorial that only Enter closes.
constexpr NavStep kTitlePath[] = {
    {"tap esc", 3500, Check::PauseOpened},
    {"sleep 100", 300, Check::Tutorial},
    {"tap a", 1800, Check::NoScene},
    {"tap down; sleep 500; tap down; sleep 500; tap down; sleep 500; tap down; sleep 500; tap down; sleep 500; "
     "tap down",
     1000, Check::TitleRow},
    {"tap enter", 1800, Check::NoScene},  // "Unsaved game data will be lost. Proceed?" (No)
    {"tap left", 1000, Check::NoScene},   // Yes
    {"tap enter", 0, Check::None},
};

// Is the screen dark around a point of the game's picture, given on a 1280x720 grid (16:9 menus)?
bool dark_at(int x, int y) {
    RECT client{};
    POINT origin{};
    const HWND window = metrics::window();
    if (!window || !GetClientRect(window, &client) || !ClientToScreen(window, &origin)) {
        return false;
    }
    const HDC screen = GetDC(nullptr);
    if (!screen) {
        return false;
    }
    int total = 0, count = 0;
    for (int dx = -3; dx <= 3; dx += 3) {
        for (int dy = -3; dy <= 3; dy += 3) {
            const COLORREF pixel = GetPixel(screen, origin.x + (x + dx) * client.right / 1280,
                                            origin.y + (y + dy) * client.bottom / 720);
            if (pixel != CLR_INVALID) {
                total += (GetRValue(pixel) * 3 + GetGValue(pixel) * 6 + GetBValue(pixel)) / 10;
                ++count;
            }
        }
    }
    ReleaseDC(nullptr, screen);
    diag::log("bench: screen at %d,%d: luminance %d", x, y, count ? total / count : -1);
    return count > 0 && total / count < 115;
}

// --- the run ------------------------------------------------------------------------------------------------------

enum class Phase {
    Idle,
    Preparing,      // worker: preset, scenes, saves.lock, safety copies
    CloseMenus,     // places only: the run may have been started from the options
    Jump,           // places only: to the next act (or to the exit place)
    WaitTitle,      // title backdrop, stable
    WriteSlot,      // worker: scene save -> dedicated slot
    NavLoad,
    WaitLoading,    // the title disappears
    WaitWorld,      // a stable camera in the world
    Settle,
    Steps,
    NavTitle,
    WaitBackTitle,
    Finishing,      // worker: restore, results
};

const char* phase_name(Phase p) {
    switch (p) {
        case Phase::Idle: return "idle";
        case Phase::Preparing: return "preparing";
        case Phase::CloseMenus: return "closing the menus";
        case Phase::Jump: return "travelling";
        case Phase::WaitTitle: return "waiting for the title screen";
        case Phase::WriteSlot: return "writing the dedicated slot";
        case Phase::NavLoad: return "loading the scene";
        case Phase::WaitLoading: return "loading";
        case Phase::WaitWorld: return "waiting for the world";
        case Phase::Settle: return "settling";
        case Phase::Steps: return "running steps";
        case Phase::NavTitle: return "returning to the title screen";
        case Phase::WaitBackTitle: return "returning to the title screen";
        case Phase::Finishing: return "finishing";
    }
    return "?";
}

struct Walk {
    enum class Sub { Observe, Act } sub = Sub::Observe;
    ULONGLONG observe_until = 0;
    double k_x = 0, k_y = 0;  // degrees per mouse pixel (signed), learned
    double speed = 0;         // metres per second of walking, learned
    // Last action, to learn from.
    enum class Last { None, Turn, Walk } last = Last::None;
    int last_dx = 0, last_dy = 0, last_hold_ms = 0;
    double before_yaw = 0, before_pitch = 0;
    double before_player[2] = {};     // estimated player position (x, z) before a walk
    double before_cam[2] = {}, before_fh[2] = {};  // camera position and horizontal forward before a turn
    // The camera orbits 2B: the player is about `boom` metres in front of it (learned from turns in place).
    double boom = 0;
    int boom_samples = 0;
    bool final_turn = false;
    int iterations = 0;
};

void horizontal(const float f[3], double out[2]) {
    const double n = std::hypot(f[0], f[2]);
    out[0] = n > 1e-6 ? f[0] / n : 1;
    out[1] = n > 1e-6 ? f[2] / n : 0;
}

struct Run {
    KeepAwake awake;  // the display stays on as long as the run exists
    Command command;
    Preset preset;
    std::vector<Scene> scenes;
    std::wstring dir;
    run_safety::Plan safety;

    Phase phase = Phase::Idle;
    ULONGLONG phase_start = 0;
    size_t scene_index = 0;
    size_t step_index = 0;
    bool step_started = false;
    ULONGLONG step_start = 0;

    // Navigation.
    std::vector<NavStep> nav;
    size_t nav_index = 0;
    bool nav_sent = false;
    ULONGLONG nav_ready_at = 0;  // when the keys finished playing
    bool pause_retried = false;
    float before_pause[3] = {};

    Walk walk;
    bool leaving = false;  // started in the world: back to the title before the first scene

    // Places (no save).
    bool places = false;
    ULONGLONG jump_tick = 0;
    bool jumped = false;    // the game is in one of our places: the player must not save there
    bool exiting = false;   // on the way back to the title
    int menu_taps = 0;
    ULONGLONG menu_tap_at = 0;
    ULONGLONG world_lost_at = 0;

    // Results (the sink runs on the writer thread).
    std::mutex mutex;
    RunResult result;
    bool have_system = false;
    std::atomic<bool> segment_done{false};
    std::atomic<bool> segment_pending{false};

    std::string stop_code, stop_message;

    // Worker for file work.
    std::thread worker;
    std::atomic<int> worker_state{0};  // 0 running, 1 ok, 2 failed
    std::string worker_code, worker_message;
};

std::unique_ptr<Run> g_run;
bool g_recovery_checked = false;
Outcome g_outcome;
std::mutex g_outcome_mutex;
bool g_has_outcome = false;

void publish_outcome(const std::string& run_id, const std::string& result, const std::string& code, const std::string& message) {
    const std::lock_guard lock(g_outcome_mutex);
    g_outcome = {run_id, result, code, message};
    g_has_outcome = true;
}


void set_phase(Phase p) {
    Run& r = *g_run;
    r.phase = p;
    r.phase_start = GetTickCount64();
    std::string what = phase_name(p);
    if (r.scene_index < r.scenes.size() && p != Phase::Preparing && p != Phase::Finishing) {
        what = r.scenes[r.scene_index].id + ": " + what;
    }
    diag::log("bench: run %s: %s", r.command.run_id.c_str(), what.c_str());
    if (p != Phase::Finishing && p != Phase::Idle) {
        metrics::status("running", r.command.run_id, "", "", what);
    }
}

void start_title_path() {
    Run& r = *g_run;
    r.nav.assign(std::begin(kTitlePath), std::end(kTitlePath));
    r.nav_index = 0;
    r.nav_sent = false;
    r.pause_retried = false;
    set_phase(Phase::NavTitle);
}

double in_phase_s() { return (GetTickCount64() - g_run->phase_start) / 1000.0; }

void start_worker(std::function<bool(Run&, std::string&, std::string&)> job) {
    Run& r = *g_run;
    if (r.worker.joinable()) {
        r.worker.join();
    }
    r.worker_state = 0;
    r.worker = std::thread([job = std::move(job), &r] {
        std::string code, message;
        const bool ok = job(r, code, message);
        r.worker_code = code;
        r.worker_message = message;
        r.worker_state = ok ? 1 : 2;
    });
}

void finish();

void stop(const std::string& code, const std::string& message) {
    Run& r = *g_run;
    if (r.phase == Phase::Finishing || r.phase == Phase::Idle) {
        return;
    }
    r.stop_code = code;
    r.stop_message = message;
    if (r.phase == Phase::NavLoad || r.phase == Phase::WaitLoading) {
        g_slot_cursor = -1;  // keys may have moved the Load Game cursor: unknown until the game restarts
        g_manual_load = false;
    }
    diag::log("bench: run %s stopped: %s: %s", r.command.run_id.c_str(), code.c_str(), message.c_str());
    if (r.jumped) {
        r.stop_message += ". The game is still in a benchmark place: return to the title screen without saving";
    }
    game_jump::drop_record();
    game_jump::stop_act();
    driver::cancel();
    if (metrics::segment_running()) {
        metrics::abort_segment(code, message);
    }
    finish();
}

// --- preparing ----------------------------------------------------------------------------------------------------

bool prepare(Run& r, std::string& code, std::string& message) {
    bool ok = false;
    const std::wstring preset_path = r.dir + L"presets\\" + wide(r.command.preset) + L".toml";
    const std::string preset_text = read_file(preset_path, ok);
    std::string error;
    if (!ok) {
        code = "E_SCENE_FILE";
        message = "no preset file presets\\" + r.command.preset + ".toml";
        return false;
    }
    if (!parse_preset(preset_text, r.command.preset, r.preset, error)) {
        code = "E_SCENE_FILE";
        message = "presets\\" + r.command.preset + ".toml: " + error;
        return false;
    }
    json::Value lock;
    bool lock_read = false;
    for (const std::string& id : r.preset.scenes) {
        Scene scene;
        const std::string text = read_file(r.dir + L"scenes\\" + wide(id) + L".toml", ok);
        if (!ok) {
            code = "E_SCENE_FILE";
            message = "no scene file scenes\\" + id + ".toml";
            return false;
        }
        if (!parse_scene(text, id, scene, error)) {
            code = "E_SCENE_FILE";
            message = "scenes\\" + id + ".toml: " + error;
            return false;
        }
        if (!r.command.record) {
            game_jump::preload_replay(id);
        }
        if (!r.scenes.empty() && r.scenes.front().place.empty() != scene.place.empty()) {
            code = "E_SCENE_FILE";
            message = "a preset cannot mix places and saves";
            return false;
        }
        if (!scene.save.empty()) {
            if (!lock_read) {
                const std::string lock_text = read_file(r.dir + L"saves\\saves.lock", ok);
                if (!ok || !json::parse(lock_text, lock) || lock.type != json::Value::Type::Object) {
                    code = "E_SCENE_SAVE_HASH";
                    message = "saves\\saves.lock missing or invalid";
                    return false;
                }
                lock_read = true;
            }
            const json::Value* expected = lock.find(scene.save);
            const std::string actual = system::sha256_file(r.dir + L"saves\\" + wide(scene.save));
            if (!expected || expected->type != json::Value::Type::String || actual.empty() ||
                actual != expected->string) {
                code = "E_SCENE_SAVE_HASH";
                message = "saves\\" + scene.save + (actual.empty() ? " is missing" : " does not match saves.lock");
                return false;
            }
        }
        r.scenes.push_back(std::move(scene));
    }
    r.safety.saves_dir = saves_dir();
    if (r.safety.saves_dir.empty() || GetFileAttributesW(r.safety.saves_dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        code = "E_SAFETY_MISMATCH";
        message = "saves folder not found (Documents\\My Games\\NieR_Automata)";
        return false;
    }
    r.safety.dedicated = kDedicated;
    r.safety.settings_file = diag::directory() + L"nier_fsr.json";
    r.safety.backup_dir = r.dir + L"run_backup";
    r.safety.marker = r.dir + L"PENDING_RESTORE.json";
    // Copied before any key is sent: the game was seen writing the player's first slot while the options were being
    // closed (B4, two bytes), and that must be undone too.
    if (!run_safety::begin(r.safety, error)) {
        code = "E_SAFETY_MISMATCH";
        message = error;
        return false;
    }
    return true;
}

bool write_slot(Run& r, std::string& code, std::string& message) {
    const Scene& scene = r.scenes[r.scene_index];
    const std::wstring source = r.dir + L"saves\\" + wide(scene.save);
    const std::wstring target = r.safety.saves_dir + L"\\" + kDedicated;
    const std::string hash = system::sha256_file(source);
    if (!CopyFileW(source.c_str(), target.c_str(), FALSE) || system::sha256_file(target) != hash) {
        code = "E_SAFETY_MISMATCH";
        message = "cannot write the dedicated slot";
        return false;
    }
    diag::log("bench: %s copied into %ls (SHA-256 %.16s...)", scene.save.c_str(), kDedicated, hash.c_str());
    return true;
}

// --- finishing ----------------------------------------------------------------------------------------------------

void finish() {
    game_jump::drop_record();  // a recording whose act did not finish
    game_jump::stop_act();
    driver::cancel();
    if (g_run->jumped) {
        game_jump::set_no_damage(false);
    }
    set_phase(Phase::Finishing);
    start_worker([](Run& run, std::string& code, std::string& message) {
        // Let an aborted segment hand its partial result back first.
        for (int i = 0; i < 200 && run.segment_pending.load(); ++i) {
            Sleep(50);
        }
        driver::stop();
        run_safety::Report report;
        std::string error;
        if (run_safety::pending(run.safety.marker) && !run_safety::restore(run.safety.marker, report, error)) {
            code = "E_SAFETY_MISMATCH";
            message = error;
        } else if (!report.unexpected.empty() && !run.places) {
            // (After a jump the game saves by itself now and then: expected, and already put back.)
            code = "E_SAFETY_MISMATCH";
            message = "changed during the run and restored:";
            for (const std::string& f : report.unexpected) {
                message += " " + f;
            }
        }
        for (const std::string& f : report.restored) {
            diag::log("bench: restored %s", f.c_str());
        }
        for (const std::string& f : report.moved) {
            diag::log("bench: moved aside %s", f.c_str());
        }
        const std::lock_guard lock(run.mutex);
        if (!code.empty() && run.stop_code.empty()) {
            run.stop_code = code;
            run.stop_message = message;
        }
        run.result.aborted_code = run.stop_code;
        run.result.aborted_message = run.stop_message;
        std::string relative;
        if (!run.command.record && !run.result.scenes.empty() && !metrics::write_run(run.result, relative)) {
            metrics::status("error", run.command.run_id, "", "E_RESULTS_WRITE", "cannot write the results file");
            publish_outcome(run.command.run_id, "", "E_RESULTS_WRITE", "cannot write the results file");
            return false;
        }
        metrics::status(run.stop_code.empty() ? "done" : "aborted", run.command.run_id, relative, run.stop_code,
                        run.stop_message);
        publish_outcome(run.command.run_id, relative, run.stop_code, run.stop_message);
        diag::log("bench: run %s %s%s%s", run.command.run_id.c_str(), run.stop_code.empty() ? "done" : "aborted",
                  relative.empty() ? "" : ", results in ", relative.c_str());
        return true;
    });
}

// --- steps --------------------------------------------------------------------------------------------------------

void begin_scene_result() {
    Run& r = *g_run;
    const std::lock_guard lock(r.mutex);
    SceneResult scene;
    scene.id = r.scenes[r.scene_index].id;
    r.result.scenes.push_back(std::move(scene));
}

// Walk toward a target with the camera from game_state (closed loop, like tools/trial/goto_spot.py).
// True when done; sets a stop code on timeout.
bool walk_step(const Step& step) {
    Run& r = *g_run;
    Walk& w = r.walk;
    const ULONGLONG now = GetTickCount64();
    if (now - r.step_start > static_cast<ULONGLONG>(step.timeout_s * 1000)) {
        stop("E_WALK_TIMEOUT", "walk_to did not reach its target in time");
        return false;
    }
    if (w.sub == Walk::Sub::Act) {
        if (driver::busy()) {
            return false;
        }
        w.sub = Walk::Sub::Observe;
        w.observe_until = now + 400;  // the camera eases after the input
        return false;
    }
    if (now < w.observe_until) {
        return false;
    }
    const ScreenClassifier& screen = game_state::screen();
    if (screen.screen() != Screen::World) {
        stop("E_UNEXPECTED_SCREEN", "the world disappeared during walk_to");
        return false;
    }
    const float* pos = screen.position();
    const float* fwd = screen.forward();
    const double yaw = yaw_deg(fwd);
    const double pitch = pitch_deg(fwd);
    double fh[2];
    horizontal(fwd, fh);
    // Learn from the last action.
    if (w.last == Walk::Last::Turn) {
        const double dyaw = wrap_deg(yaw - w.before_yaw);
        if (w.last_dx && std::fabs(dyaw) > 0.3) w.k_x = dyaw / w.last_dx;
        const double dpitch = pitch - w.before_pitch;
        if (w.last_dy && std::fabs(dpitch) > 0.3) w.k_y = dpitch / w.last_dy;
        // Turning in place: the camera moved on a circle around 2B, |delta camera| = boom * |delta forward|.
        const double df = std::hypot(fh[0] - w.before_fh[0], fh[1] - w.before_fh[1]);
        const double dc = std::hypot(pos[0] - w.before_cam[0], pos[2] - w.before_cam[1]);
        if (w.last_dy == 0 && df > 0.15) {
            const double sample = dc / df;
            if (sample > 1 && sample < 12) {
                w.boom = (w.boom * w.boom_samples + sample) / (w.boom_samples + 1);
                ++w.boom_samples;
            }
        }
    }
    const double boom = w.boom > 0 ? w.boom : 4.0;
    const double player[2] = {pos[0] + boom * fh[0], pos[2] + boom * fh[1]};
    if (w.last == Walk::Last::Walk) {
        const double moved = std::hypot(player[0] - w.before_player[0], player[1] - w.before_player[1]);
        if (moved > 0.3) w.speed = moved / (w.last_hold_ms / 1000.0 + 0.3);
    }
    w.last = Walk::Last::None;
    // The target is a camera position (recorded while the player stood there, looking along final_forward).
    double goal[2] = {step.target[0], step.target[2]};
    if (step.has_final_forward) {
        double ffh[2];
        horizontal(step.final_forward, ffh);
        goal[0] += boom * ffh[0];
        goal[1] += boom * ffh[1];
    }
    const double dx = goal[0] - player[0];
    const double dz = goal[1] - player[1];
    const double dist = std::hypot(dx, dz);
    if (++w.iterations <= 60) {
        diag::log("bench: walk: player (%.1f %.1f), %.2f m to go, yaw %.0f, boom %.1f m (%d), %.2f m/s, %.3f deg/px",
                  player[0], player[1], dist, yaw, boom, w.boom_samples, w.speed, w.k_x);
    }
    double target_yaw, target_pitch = 0, tol = 6;
    bool turn_pitch = false;
    if (dist < step.tolerance_m || w.final_turn) {
        if (!step.has_final_forward) {
            diag::log("bench: walk_to reached (%.1f %.1f %.1f), %.2f m from the target", pos[0], pos[1], pos[2], dist);
            return true;
        }
        w.final_turn = true;
        target_yaw = yaw_deg(step.final_forward);
        target_pitch = pitch_deg(step.final_forward);
        tol = 2.5;
        turn_pitch = true;
    } else {
        target_yaw = std::atan2(dz, dx) * 180.0 / kPi;
    }
    const double err = wrap_deg(target_yaw - yaw);
    const double perr = turn_pitch ? target_pitch - pitch : 0;
    if (std::fabs(err) >= tol || std::fabs(perr) >= tol) {
        int px = 0, py = 0;
        if (std::fabs(err) >= tol) px = w.k_x != 0 ? static_cast<int>(err / w.k_x) : (err > 0 ? 120 : -120);
        if (std::fabs(perr) >= tol) py = w.k_y != 0 ? static_cast<int>(perr / w.k_y) : (perr > 0 ? 60 : -60);
        px = px > 900 ? 900 : px < -900 ? -900 : px;
        py = py > 400 ? 400 : py < -400 ? -400 : py;
        w.last = Walk::Last::Turn;
        w.last_dx = px;
        w.last_dy = py;
        w.before_yaw = yaw;
        w.before_pitch = pitch;
        w.before_cam[0] = pos[0];
        w.before_cam[1] = pos[2];
        w.before_fh[0] = fh[0];
        w.before_fh[1] = fh[1];
        Action a;
        a.kind = Action::Kind::Mouse;
        a.dx = px;
        a.dy = py;
        a.ms = 300;
        driver::queue({a});
        w.sub = Walk::Sub::Act;
        return false;
    }
    if (w.final_turn) {
        diag::log("bench: walk_to done at (%.1f %.1f %.1f), %.2f m from the target, looking %.2f %.2f %.2f", pos[0],
                  pos[1], pos[2], dist, fwd[0], fwd[1], fwd[2]);
        return true;
    }
    int hold = w.speed > 0 ? static_cast<int>(1000 * 0.7 * dist / w.speed) : 700;
    hold = hold < 250 ? 250 : hold > 1800 ? 1800 : hold;
    w.last = Walk::Last::Walk;
    w.last_hold_ms = hold;
    w.before_player[0] = player[0];
    w.before_player[1] = player[1];
    Action down, wait, up;
    down.kind = Action::Kind::Hold;
    down.key = "w";
    wait.kind = Action::Kind::Sleep;
    wait.ms = hold;
    up.kind = Action::Kind::Release;
    up.key = "w";
    driver::queue({down, wait, up});
    w.sub = Walk::Sub::Act;
    return false;
}

void next_step() {
    Run& r = *g_run;
    ++r.step_index;
    r.step_started = false;
}

void run_steps() {
    Run& r = *g_run;
    const Scene& scene = r.scenes[r.scene_index];
    if (r.step_index >= scene.steps.size()) {
        if (!r.places) {
            start_title_path();
            return;
        }
        ++r.scene_index;
        if (r.scene_index < r.scenes.size()) {
            set_phase(Phase::Jump);
        } else if (!r.preset.exit_place.empty()) {
            r.exiting = true;
            set_phase(Phase::Jump);
        } else {
            r.exiting = true;
            start_title_path();
        }
        return;
    }
    const Step& step = scene.steps[r.step_index];
    const ULONGLONG now = GetTickCount64();
    if (!r.step_started) {
        r.step_started = true;
        r.step_start = now;
        switch (step.kind) {
            case Step::Kind::Wait:
                break;
            case Step::Kind::Input:
                driver::queue(step.actions);
                break;
            case Step::Kind::WalkTo:
                r.walk = Walk{};
                r.walk.observe_until = now;
                diag::log("bench: walk_to (%.1f %.1f %.1f)", step.target[0], step.target[1], step.target[2]);
                break;
            case Step::Kind::Segment: {
                Command c;
                c.run_id = r.command.run_id;
                c.scene = scene.id;
                c.name = step.name;
                c.duration_s = step.duration_s;
                c.warmup_s = step.warmup_s;
                c.wait_uncapped = false;
                r.segment_done = false;
                r.segment_pending = true;
                Run* run = &r;
                const bool started = metrics::start_segment(c, [run](metrics::SegmentDone&& done) {
                    {
                        const std::lock_guard lock(run->mutex);
                        if (!run->have_system) {
                            run->result.system = done.system;
                            run->result.settings = done.settings;
                            run->have_system = true;
                        }
                        if (!run->result.scenes.empty()) {
                            run->result.scenes.back().segments.push_back(std::move(done.result));
                        }
                    }
                    run->segment_pending = false;
                    run->segment_done = true;
                });
                if (!started) {
                    r.segment_pending = false;
                    stop("E_BUSY", "a manual segment is running");
                    return;
                }
                const bool played = step.camera == "walk" || step.camera == "fight";
                if (step.camera == "input") {
                    driver::queue(step.actions);
                } else if (step.camera == "flight") {
                    game_jump::start_flight();
                } else if (played && r.command.record) {
                    game_jump::start_record(scene.id);
                } else if (played && game_jump::start_replay(scene.id, step.camera == "fight")) {
                    // the recorded act is played again
                } else if (step.camera == "walk" && !game_jump::start_stroll()) {
                    diag::log("bench: %s: no stroll, the camera stays still", scene.id.c_str());
                } else if (step.camera == "fight" && !game_jump::start_fight(step.fight)) {
                    diag::log("bench: %s: no fight, the camera stays still", scene.id.c_str());
                }
                break;
            }
        }
    }
    switch (step.kind) {
        case Step::Kind::Wait:
            if (now - r.step_start >= static_cast<ULONGLONG>(step.seconds * 1000)) next_step();
            break;
        case Step::Kind::Input:
            if (!driver::busy()) next_step();
            break;
        case Step::Kind::WalkTo:
            if (walk_step(step)) next_step();
            break;
        case Step::Kind::Segment:
            // Boss fights cut to short scenes of their own: places get more patience than saves.
            if (game_state::screen().screen() != Screen::World &&
                game_state::screen().stable_s() > (r.places ? 8.0 : 1.0)) {
                stop("E_UNEXPECTED_SCREEN", "the world disappeared during a segment");
                return;
            }
            if (r.segment_done.load()) {
                game_jump::stop_act();
                driver::cancel();  // the input of a moving segment may run a little longer
                next_step();
            }
            break;
    }
}

// --- navigation ---------------------------------------------------------------------------------------------------

// Plays the current path; returns true when its last keys were sent and played.
bool navigate() {
    Run& r = *g_run;
    const ScreenClassifier& screen = game_state::screen();
    const NavStep step = r.nav[r.nav_index];  // a copy: a check may insert steps
    const ULONGLONG now = GetTickCount64();
    if (!r.nav_sent) {
        if (step.check == Check::PauseOpened) {
            for (int i = 0; i < 3; ++i) r.before_pause[i] = screen.position()[i];
        }
        driver::queue(actions(step.keys));
        r.nav_sent = true;
        r.nav_ready_at = 0;
        return false;
    }
    if (driver::busy()) {
        return false;
    }
    if (r.nav_ready_at == 0) {
        r.nav_ready_at = now;
    }
    if (now - r.nav_ready_at < static_cast<ULONGLONG>(step.settle_ms)) {
        return false;
    }
    bool ok = true;
    switch (step.check) {
        case Check::None:
            break;
        case Check::Title:
            ok = screen.screen() == Screen::Title;
            break;
        case Check::NoScene:
            ok = screen.screen() == Screen::NoScene;
            break;
        case Check::Tutorial:
            if (dark_at(1262, 300)) {
                r.nav.insert(r.nav.begin() + r.nav_index + 1, NavStep{"tap enter", 2000, Check::None});
            }
            break;
        case Check::TitleRow:
            ok = screen.screen() == Screen::NoScene;
            if (ok && !dark_at(400, 477)) {
                r.nav.insert(r.nav.begin() + r.nav_index + 1, NavStep{"tap down", 1000, Check::TitleRowLow});
            }
            break;
        case Check::TitleRowLow:
            ok = screen.screen() == Screen::NoScene && dark_at(400, 502);
            break;
        case Check::PauseOpened: {
            const float* p = screen.position();
            const double moved = std::hypot(p[0] - r.before_pause[0], p[2] - r.before_pause[2]);
            ok = screen.screen() == Screen::NoScene || (screen.screen() == Screen::World && moved > 100);
            if (!ok && !r.pause_retried && screen.screen() == Screen::World) {
                r.pause_retried = true;  // the key may have been lost: one more Esc, then the same check
                diag::log("bench: the pause menu did not open, one more Esc");
                r.nav_sent = false;
                return false;
            }
            break;
        }
    }
    if (!ok) {
        char why[160];
        std::snprintf(why, sizeof(why), "after \"%s\" the screen is %s", step.keys, screen_name(screen.screen()));
        stop("E_UNEXPECTED_SCREEN", why);
        return false;
    }
    ++r.nav_index;
    r.nav_sent = false;
    return r.nav_index >= r.nav.size();
}

// --- per frame ----------------------------------------------------------------------------------------------------

void tick() {
    Run& r = *g_run;
    if (r.phase != Phase::Preparing && r.phase != Phase::Finishing) {
        std::string what;
        if (driver::user_input(&what)) {
            stop("E_USER_INPUT", "player input (" + what + ")");
            return;
        }
        if (driver::focus_lost()) {
            stop("E_FOCUS_LOST", "another window took the foreground");
            return;
        }
    }
    const ScreenClassifier& screen = game_state::screen();
    switch (r.phase) {
        case Phase::Idle:
            return;
        case Phase::Preparing:
            if (r.worker_state == 1) {
                r.result.run_id = r.command.run_id;
                r.result.preset = r.preset.id;
                r.result.started = now_iso();
                driver::set_window(metrics::window());
                driver::start();
                if (r.command.record) {
                    driver::let_the_player_play();
                }
                r.places = !r.scenes.empty() && !r.scenes.front().place.empty();
                if (r.places) {
                    set_phase(Phase::CloseMenus);
                } else if (screen.screen() == Screen::World) {
                    r.leaving = true;
                    start_title_path();
                } else {
                    set_phase(Phase::WaitTitle);
                }
            } else if (r.worker_state == 2) {
                // Nothing was copied (or the copy failed before the marker): nothing to restore.
                diag::log("bench: run %s refused: %s: %s", r.command.run_id.c_str(), r.worker_code.c_str(),
                          r.worker_message.c_str());
                metrics::status("error", r.command.run_id, "", r.worker_code, r.worker_message);
                publish_outcome(r.command.run_id, "", r.worker_code, r.worker_message);
                r.worker.join();
                g_run.reset();
            }
            return;
        case Phase::CloseMenus: {
            // One Esc at a time until the world is back. On the title screen the menus cannot be told apart from
            // "Press Any Button": three Esc close whatever is open there.
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG wait = screen.screen() == Screen::Title ? 1500 : 2500;
            if (driver::busy() || now - r.menu_tap_at < wait) {
                return;
            }
            if ((screen.screen() == Screen::World && screen.stable_s() >= 1.5) ||
                (screen.screen() == Screen::Title && r.menu_taps >= 3)) {
                set_phase(Phase::Jump);
            } else if (r.menu_taps >= 8) {
                stop("E_UNEXPECTED_SCREEN", "the menus did not close");
            } else if (screen.screen() != Screen::World) {
                driver::queue(actions("tap esc"));
                ++r.menu_taps;
                r.menu_tap_at = now;
            }
            return;
        }
        case Phase::Jump: {
            if (driver::busy() || in_phase_s() < 1.0) {
                return;
            }
            const std::string& place = r.exiting ? r.preset.exit_place : r.scenes[r.scene_index].place;
            if (!r.exiting) {
                begin_scene_result();
            }
            game_jump::Request request;
            if (!game_jump::parse(place, request) || !game_jump::go(request)) {
                stop("E_JUMP", "cannot travel to \"" + place + "\"");
                return;
            }
            r.jumped = true;
            r.jump_tick = GetTickCount64();
            set_phase(Phase::WaitLoading);
            return;
        }
        case Phase::WaitTitle:
            // "Press Any Button" ignores keys for more than 10 s after the backdrop appears (B2, a lost Enter at 10.6 s).
            if (screen.screen() == Screen::Title && screen.stable_s() >= 15.0) {
                set_phase(Phase::WriteSlot);
                start_worker(write_slot);
            } else if (in_phase_s() > 60) {
                stop("E_UNEXPECTED_SCREEN", "the title screen is not shown");
            }
            return;
        case Phase::WriteSlot:
            if (r.worker_state == 1) {
                begin_scene_result();
                if (g_manual_load) {
                    g_slot_cursor = manual_cursor(r.safety.saves_dir);
                    g_manual_load = false;
                }
                if (!cursor_keys()) {
                    stop("E_SLOT_CURSOR", kUnknownCursor);
                    return;
                }
                r.nav.assign(std::begin(kLoadPath), std::end(kLoadPath));
                r.nav[2].keys = cursor_keys();
                r.nav_index = 0;
                r.nav_sent = false;
                set_phase(Phase::NavLoad);
            } else if (r.worker_state == 2) {
                stop(r.worker_code, r.worker_message);
            }
            return;
        case Phase::NavLoad:
            if (navigate()) {
                set_phase(Phase::WaitLoading);
            }
            return;
        case Phase::WaitLoading:
            if (r.places) {
                // A jump usually shows a loading screen; between close places it may not.
                if (screen.screen() == Screen::NoScene || (screen.screen() == Screen::World && in_phase_s() > 12)) {
                    set_phase(Phase::WaitWorld);
                } else if (in_phase_s() > 40) {
                    stop("E_LOAD_TIMEOUT", "the place did not load");
                }
                return;
            }
            if (screen.screen() == Screen::NoScene) {
                g_slot_cursor = kDedicatedIndex;  // the list keeps this position until the game closes
                set_phase(Phase::WaitWorld);
            } else if (in_phase_s() > 20) {
                stop("E_LOAD_TIMEOUT", "the game did not start loading (wrong menu?)");
            }
            return;
        case Phase::WaitWorld:
            if (screen.screen() == Screen::World && screen.stable_s() >= 1.0) {
                if (r.places && !r.exiting && !r.result.scenes.empty()) {
                    const std::lock_guard lock(r.mutex);
                    r.result.scenes.back().load_s = (GetTickCount64() - r.jump_tick) / 1000.0 - 1.0;  // the stable second
                }
                set_phase(Phase::Settle);
            } else if (in_phase_s() > 180) {
                stop("E_LOAD_TIMEOUT", "loading took more than 3 minutes");
            }
            return;
        case Phase::Settle: {
            if (r.exiting) {
                if (in_phase_s() >= 2.5) {
                    start_title_path();
                }
                return;
            }
            const Scene& scene = r.scenes[r.scene_index];
            if (screen.screen() != Screen::World) {
                stop("E_UNEXPECTED_SCREEN", "the world disappeared after loading");
                return;
            }
            if (in_phase_s() < scene.settle_s) {
                return;
            }
            const float* p = screen.position();
            double error_m = -1;
            if (scene.has_spawn) {
                error_m = std::sqrt((p[0] - scene.spawn[0]) * (p[0] - scene.spawn[0]) +
                                    (p[1] - scene.spawn[1]) * (p[1] - scene.spawn[1]) +
                                    (p[2] - scene.spawn[2]) * (p[2] - scene.spawn[2]));
            }
            {
                const std::lock_guard lock(r.mutex);
                r.result.scenes.back().spawn_error_m = error_m;
            }
            diag::log("bench: %s loaded at (%.2f %.2f %.2f), %.2f m from the expected spawn", scene.id.c_str(), p[0],
                      p[1], p[2], error_m);
            if (scene.has_spawn && error_m > scene.spawn_tolerance_m) {
                stop("E_WRONG_SPAWN", "the loaded position is not the scene's");
                return;
            }
            r.step_index = 0;
            r.step_started = false;
            set_phase(Phase::Steps);
            return;
        }
        case Phase::Steps:
            run_steps();
            return;
        case Phase::NavTitle:
            if (navigate()) {
                set_phase(Phase::WaitBackTitle);
            }
            return;
        case Phase::WaitBackTitle:
            if (r.places) {
                if (screen.screen() == Screen::Title && screen.stable_s() >= 1.5) {
                    r.jumped = false;
                    game_jump::set_no_damage(false);
                    finish();
                } else if (in_phase_s() > 60) {
                    stop("E_UNEXPECTED_SCREEN", "the title screen did not come back");
                }
                return;
            }
            if (screen.screen() == Screen::Title && screen.stable_s() >= 15.0) {
                if (r.leaving) {
                    r.leaving = false;
                    set_phase(Phase::WriteSlot);
                    start_worker(write_slot);
                    return;
                }
                ++r.scene_index;
                if (r.scene_index >= r.scenes.size()) {
                    finish();
                } else {
                    set_phase(Phase::WriteSlot);
                    start_worker(write_slot);
                }
            } else if (in_phase_s() > 40) {
                stop("E_UNEXPECTED_SCREEN", "the title screen did not come back");
            }
            return;
        case Phase::Finishing:
            if (r.worker_state != 0) {
                r.worker.join();
                g_run.reset();
            }
            return;
    }
}

void recover() {
    g_recovery_checked = true;
    const std::wstring marker = metrics::directory() + L"PENDING_RESTORE.json";
    if (!run_safety::pending(marker)) {
        return;
    }
    diag::log("bench: a previous run was not finished: restoring its files");
    std::thread([marker] {
        run_safety::Report report;
        std::string error;
        if (!run_safety::restore(marker, report, error)) {
            diag::log("bench: RESTORE FAILED: %s (PENDING_RESTORE.json kept)", error.c_str());
            metrics::status("error", "", "", "E_SAFETY_MISMATCH", "restore after a crash failed: " + error);
            return;
        }
        for (const std::string& f : report.restored) {
            diag::log("bench: restored %s", f.c_str());
        }
        for (const std::string& f : report.moved) {
            diag::log("bench: moved aside %s", f.c_str());
        }
        diag::log("bench: files of the interrupted run restored");
    }).detach();
}

}  // namespace

void on_command(const Command& command) {
    if (command.kind == Command::Kind::Abort) {
        if (g_run && g_run->phase != Phase::Preparing) {
            stop("E_ABORTED", "abort command");
        }
        return;
    }
    if (g_run) {
        metrics::status("error", command.run_id, "", "E_BUSY", "a run is already in progress");
        return;
    }
    const std::wstring marker = metrics::directory() + L"PENDING_RESTORE.json";
    if (run_safety::pending(marker)) {
        metrics::status("error", command.run_id, "", "E_SAFETY_MISMATCH", "a previous run is not restored yet");
        return;
    }
    g_run = std::make_unique<Run>();
    g_run->command = command;
    g_run->dir = metrics::directory();
    diag::log("bench: run %s: preset %s", command.run_id.c_str(), command.preset.c_str());
    if (!g_run->awake.active()) {
        diag::log("bench: Windows refused to keep the display on; it may go to sleep during the run");
    }
    set_phase(Phase::Preparing);
    start_worker(prepare);
}

void on_frame(double) {
    if (!g_recovery_checked) {
        recover();
    }
    // Outside runs, a load from the title by the player moves the Load Game cursor somewhere we do not know.
    static Screen last_seen = Screen::Boot;
    const Screen now = game_state::screen().screen();
    if (now != Screen::NoScene && now != last_seen) {
        if (!g_run && last_seen == Screen::Title && now == Screen::World) {
            g_manual_load = true;
            diag::log("bench: a save was loaded by hand");
        }
        last_seen = now;
    }
    if (g_run) {
        tick();
    }
}

bool running() { return g_run != nullptr; }

std::string start_blocker() {
    if (g_run) {
        return "A benchmark is already running.";
    }
    if (run_safety::pending(metrics::directory() + L"PENDING_RESTORE.json")) {
        return "The files of an interrupted run are not restored yet: restart the game.";
    }
    return {};
}

Progress progress() {
    Progress out;
    if (!g_run) {
        return out;
    }
    const Run& r = *g_run;
    out.active = true;
    out.title = "Benchmark";
    if (r.scene_index < r.scenes.size() && !r.scenes[r.scene_index].title.empty()) {
        out.title = r.scenes[r.scene_index].title;
        out.card = r.scenes[r.scene_index].card;
        out.act = static_cast<int>(r.scene_index) + 1;
        out.acts = static_cast<int>(r.scenes.size());
        // The title card: while the act loads and during its first seconds.
        out.loading = r.places && (r.phase == Phase::Jump || r.phase == Phase::WaitLoading ||
                                   r.phase == Phase::WaitWorld);
        out.opening = r.places && r.phase == Phase::Steps && r.step_index == 0 &&
                      GetTickCount64() - r.step_start < 3500;
    }
    out.segment = phase_name(r.phase);
    if (r.phase == Phase::Steps && r.step_index < r.scenes[r.scene_index].steps.size()) {
        const Step& step = r.scenes[r.scene_index].steps[r.step_index];
        if (step.kind == Step::Kind::Segment && r.step_started) {
            out.segment = r.places ? "" : step.name;
            const double total = step.warmup_s + step.duration_s;
            const double done = (GetTickCount64() - r.step_start) / 1000.0;
            out.fraction = static_cast<float>(total > 0 && done < total ? done / total : 1.0);
        } else {
            out.segment = step.kind == Step::Kind::WalkTo ? "walking to the viewpoint" : "preparing the shot";
        }
    }
    if (r.places && r.phase != Phase::Steps) {
        out.segment.clear();  // no technical wording on the show
    }
    if (r.command.record) {
        out.opening = false;
        out.card = "Your turn when the picture appears.";
        if (r.phase == Phase::Steps && out.fraction >= 0) {
            const Step& step = r.scenes[r.scene_index].steps[r.step_index];
            const double left = (1 - out.fraction) * (step.warmup_s + step.duration_s);
            out.segment = "RECORDING - play now: " + std::to_string(static_cast<int>(left + 0.999)) + " s left";
        }
    }
    return out;
}

bool take_outcome(Outcome& out) {
    const std::lock_guard lock(g_outcome_mutex);
    if (!g_has_outcome) {
        return false;
    }
    g_has_outcome = false;
    out = g_outcome;
    return true;
}

}  // namespace bench::controller
