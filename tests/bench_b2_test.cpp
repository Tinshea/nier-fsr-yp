// Benchmark (B2): screen classifier replayed on frames recorded in game, TOML subset, scene and preset files, action
// lists, the run command, and the in-game safety cycle on a fake saves folder.
//
// Arguments: <tests/data/bench_states folder> <bench folder of the repository>
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "bench/camera_path.h"
#include "bench/json.h"
#include "bench/results.h"
#include "bench/run_safety.h"
#include "bench/scene.h"
#include "bench/screen.h"
#include "bench/system_info.h"
#include "bench/toml.h"

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);      \
            return 1;                                                       \
        }                                                                   \
    } while (false)

namespace {

std::string read_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

struct Frame {
    bench::FrameSignals signals;
    std::string label;
};

std::vector<Frame> load_states(const std::string& path) {
    std::vector<Frame> frames;
    std::ifstream f(path);
    std::string line;
    std::getline(f, line);  // header
    while (std::getline(f, line)) {
        std::stringstream s(line);
        std::string cell;
        std::vector<std::string> c;
        while (std::getline(s, cell, ',')) c.push_back(cell);
        if (c.size() < 10) continue;
        Frame fr;
        fr.signals.ms = std::stod(c[0]);
        fr.signals.scene = c[1] == "1";
        fr.signals.continuous = c[2] == "1";
        for (int i = 0; i < 3; ++i) {
            fr.signals.position[i] = std::stof(c[3 + i]);
            fr.signals.forward[i] = std::stof(c[6 + i]);
        }
        fr.label = c[9];
        frames.push_back(fr);
    }
    return frames;
}

// Session 1: title -> menus -> load slot 3 -> park -> pause (map, then SYSTEM) -> back to the title. Each frame
// carries the label of the screen it was recorded on.
int test_screens_session1(const std::string& dir) {
    const auto frames = load_states(dir + "/b2_s1_title_load_pause_title.csv");
    CHECK(frames.size() > 20000);
    bench::ScreenClassifier c;
    std::map<std::string, std::map<bench::Screen, int>> by_label;
    std::vector<bench::Screen> sequence;
    for (const Frame& f : frames) {
        c.feed(f.signals);
        by_label[f.label][c.screen()]++;
        if (sequence.empty() || sequence.back() != c.screen()) sequence.push_back(c.screen());
    }
    const auto share = [&](const char* label, bench::Screen s) {
        int total = 0;
        for (const auto& [screen, n] : by_label[label]) total += n;
        return total ? static_cast<double>(by_label[label][s]) / total : 0.0;
    };
    // Menus over the title backdrop.
    CHECK(share("main_menu", bench::Screen::Title) == 1.0);
    CHECK(share("load_menu", bench::Screen::Title) == 1.0);
    CHECK(share("start_menu", bench::Screen::Title) == 1.0);
    CHECK(share("title_again", bench::Screen::Title) == 1.0);
    // Gameplay, and the SYSTEM page of the pause menu.
    CHECK(share("gameplay_idle", bench::Screen::World) == 1.0);
    CHECK(share("pause_system", bench::Screen::NoScene) == 1.0);
    // The whole session, as the controller sees it.
    const std::vector<bench::Screen> expected = {
        bench::Screen::NoScene, bench::Screen::Title,   bench::Screen::NoScene, bench::Screen::Title,
        bench::Screen::NoScene, bench::Screen::World,   bench::Screen::NoScene, bench::Screen::Title};
    for (size_t i = 0; i < sequence.size(); ++i) std::printf("%s ", bench::screen_name(sequence[i]));
    std::printf("\n");
    CHECK(sequence == expected);
    return 0;
}

// Session 2 (no labels): menus explored, slot 3 loaded, pause opened twice, back to the title.
int test_screens_session2(const std::string& dir) {
    const auto frames = load_states(dir + "/b2_s2_menus_load_pause_title.csv");
    CHECK(frames.size() > 10000);
    bench::ScreenClassifier c;
    std::vector<bench::Screen> sequence;
    double longest_world = 0;
    for (const Frame& f : frames) {
        c.feed(f.signals);
        if (sequence.empty() || sequence.back() != c.screen()) sequence.push_back(c.screen());
        if (c.screen() == bench::Screen::World) longest_world = std::fmax(longest_world, c.stable_s());
    }
    for (size_t i = 0; i < sequence.size(); ++i) std::printf("%s ", bench::screen_name(sequence[i]));
    std::printf("\n");
    CHECK(sequence.front() == bench::Screen::NoScene);
    CHECK(sequence.back() == bench::Screen::Title);
    int worlds = 0;
    for (const bench::Screen s : sequence) worlds += s == bench::Screen::World;
    CHECK(worlds >= 1);
    CHECK(longest_world > 10);
    return 0;
}

int test_toml() {
    bench::json::Value v;
    std::string error;
    const char* text =
        "# comment\n"
        "id = \"x\"  # trailing comment\r\n"
        "n = 1_000\n"
        "f = -2.5e1\n"
        "b = true\n"
        "lit = 'C:\\path'\n"
        "esc = \"a\\\"b\\u00e9\"\n"
        "arr = [1, 2,\n  3, # inside\n]\n"
        "inl = { a = 1, b = \"two\" }\n"
        "[table]\n"
        "k = false\n"
        "[[steps]]\n"
        "kind = \"wait\"\n"
        "[[steps]]\n"
        "kind = \"segment\"\n";
    CHECK(bench::toml::parse(text, v, &error));
    CHECK(v.find("id")->string == "x");
    CHECK(v.find("n")->number == 1000);
    CHECK(v.find("f")->number == -25);
    CHECK(v.find("b")->boolean);
    CHECK(v.find("lit")->string == "C:\\path");
    CHECK(v.find("esc")->string == "a\"b\xC3\xA9");
    CHECK(v.find("arr")->array.size() == 3 && v.find("arr")->array[2].number == 3);
    CHECK(v.find("inl")->find("b")->string == "two");
    CHECK(v.find("table")->find("k")->type == bench::json::Value::Type::Bool);
    CHECK(v.find("steps")->array.size() == 2);
    CHECK(v.find("steps")->array[1].find("kind")->string == "segment");
    CHECK(!bench::toml::parse("a.b = 1\n", v, &error));
    CHECK(!bench::toml::parse("a = 1\na = 2\n", v, &error));
    CHECK(error.find("line 2") != std::string::npos);
    CHECK(!bench::toml::parse("a = \"open\n", v, &error));
    CHECK(!bench::toml::parse("a = 1 b\n", v, &error));
    CHECK(!bench::toml::parse("[t]\n[t]\n", v, &error));
    return 0;
}

int test_actions() {
    std::vector<bench::Action> a;
    std::string error;
    CHECK(bench::parse_actions("tap enter; sleep 500; hold w; release w; mouse 100 -20 300", a, error));
    CHECK(a.size() == 5 && a[0].kind == bench::Action::Kind::Tap && a[0].key == "enter");
    CHECK(a[4].kind == bench::Action::Kind::Mouse && a[4].dx == 100 && a[4].dy == -20 && a[4].ms == 300);
    CHECK(bench::duration_ms(a) == 80 + 500 + 300);
    CHECK(bench::scan_code("up") == 0x148 && bench::scan_code("enter") == 0x1C);
    CHECK(!bench::parse_actions("tap nope", a, error));
    CHECK(!bench::parse_actions("jump 3", a, error));
    CHECK(!bench::parse_actions("mouse 1 2", a, error));
    CHECK(!bench::parse_actions("sleep 5 6", a, error));
    CHECK(!bench::parse_actions(" ; ", a, error));
    // The menu paths of controller.cpp, letter for letter.
    for (const char* path : {"tap enter", "tap up", "tap left", "tap esc", "tap a",
                             "tap down; sleep 500; tap down; sleep 500; tap down; sleep 500; tap down; sleep 500; "
                             "tap down; sleep 500; tap down; sleep 500; tap down"}) {
        CHECK(bench::parse_actions(path, a, error));
    }
    CHECK(a.size() == 13);
    return 0;
}

int test_scene_files(const std::string& bench_dir) {
    bench::Scene scene;
    std::string error;
    const std::string text = read_text(bench_dir + "/scenes/park_fireworks.toml");
    CHECK(!text.empty());
    if (!bench::parse_scene(text, "park_fireworks", scene, error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    CHECK(scene.save == "park_fireworks.dat" && scene.has_spawn);
    CHECK(std::fabs(scene.spawn[0] - 642.83f) < 0.01f && scene.spawn_tolerance_m == 8.0);
    CHECK(scene.steps.size() == 4);
    CHECK(scene.steps[0].kind == bench::Step::Kind::WalkTo && scene.steps[0].has_final_forward);
    CHECK(scene.steps[2].kind == bench::Step::Kind::Segment && scene.steps[2].camera == "hold");
    CHECK(scene.steps[3].camera == "input" && scene.steps[3].actions.size() == 1);
    CHECK(!bench::parse_scene(text, "other", scene, error));  // id must match the file

    bench::Preset preset;
    CHECK(bench::parse_preset(read_text(bench_dir + "/presets/quick.toml"), "quick", preset, error));
    CHECK(preset.scenes.size() == 1 && preset.scenes[0] == "park_fireworks");

    const std::string base = "id = \"s\"\nsave = \"s.dat\"\n";
    CHECK(!bench::parse_scene(base, "s", scene, error));  // no steps
    CHECK(!bench::parse_scene(base + "[[steps]]\nkind = \"wait\"\nseconds = 1\n", "s", scene, error));  // no segment
    CHECK(!bench::parse_scene(base + "[[steps]]\nkind = \"segment\"\nname = \"a\"\nduration_s = 5\ncolor = 1\n", "s",
                              scene, error));  // unknown key
    CHECK(error.find("color") != std::string::npos);
    CHECK(!bench::parse_scene(base + "[[steps]]\nkind = \"segment\"\nname = \"a\"\nduration_s = 5\n"
                                     "camera = \"path:x.toml\"\n", "s", scene, error));  // path without fallback
    CHECK(!bench::parse_scene(base + "[[steps]]\nkind = \"segment\"\nname = \"a\"\nduration_s = 5\n"
                                     "[[steps]]\nkind = \"segment\"\nname = \"a\"\nduration_s = 5\n", "s", scene,
                              error));  // two segments with one name
    CHECK(!bench::parse_scene("id = \"s\"\nsave = \"../x\"\n[[steps]]\nkind = \"segment\"\nname = \"a\"\n"
                              "duration_s = 5\n", "s", scene, error));  // save outside saves/
    CHECK(bench::parse_scene(base + "[[steps]]\nkind = \"segment\"\nname = \"a\"\nduration_s = 5\n", "s", scene, error));
    return 0;
}

int test_run_command() {
    bench::Command c;
    std::string code, message;
    CHECK(bench::parse_command("{\"command\": \"run\", \"run_id\": \"quick_1\", \"preset\": \"quick\"}", c, code,
                               message));
    CHECK(c.kind == bench::Command::Kind::Run && c.preset == "quick" && c.run_id == "quick_1");
    CHECK(!bench::parse_command("{\"command\": \"run\", \"run_id\": \"q\", \"preset\": \"../x\"}", c, code, message));
    CHECK(!bench::parse_command("{\"command\": \"run\", \"run_id\": \"q\"}", c, code, message));
    CHECK(!bench::parse_command("{\"command\": \"run\", \"run_id\": \"q\", \"preset\": \"p\", \"x\": 1}", c, code,
                                message));
    CHECK(code == "E_CONFIG_KEY");
    return 0;
}

bool write_file(const std::wstring& path, const std::string& text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

std::string read_wide(const std::wstring& path) {
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") == 0 && f) {
        char b[256];
        size_t n;
        while ((n = std::fread(b, 1, sizeof(b), f)) > 0) text.append(b, n);
        std::fclose(f);
    }
    return text;
}

int test_run_safety() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"nier_fsr_b2_test_" + std::to_wstring(GetCurrentProcessId());
    const std::wstring saves = root + L"\\saves";
    const std::wstring bench = root + L"\\bench";
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(saves.c_str(), nullptr);
    CreateDirectoryW(bench.c_str(), nullptr);
    CHECK(write_file(saves + L"\\SlotData_0.dat", "player slot"));
    CHECK(write_file(saves + L"\\SystemData.dat", "system"));
    CHECK(write_file(root + L"\\nier_fsr.json", "{\"fsr\": true}"));
    bench::run_safety::Plan plan{saves, L"SlotData_2.dat", root + L"\\nier_fsr.json", bench + L"\\run_backup",
                                 bench + L"\\PENDING_RESTORE.json"};
    std::string error;
    CHECK(bench::run_safety::begin(plan, error));
    CHECK(bench::run_safety::pending(plan.marker));
    CHECK(!bench::run_safety::begin(plan, error));  // a second run refuses while the first is not restored

    // Normal run: the dedicated slot appears (scene save), nier_fsr.json is switched live.
    CHECK(write_file(saves + L"\\SlotData_2.dat", "scene save"));
    CHECK(write_file(root + L"\\nier_fsr.json", "{\"fsr\": false}"));
    bench::run_safety::Report report;
    CHECK(bench::run_safety::restore(plan.marker, report, error));
    CHECK(!bench::run_safety::pending(plan.marker));
    CHECK(report.unexpected.empty());
    CHECK(report.restored.size() == 1 && report.moved.size() == 1);  // nier_fsr.json back; the slot moved aside
    CHECK(read_wide(root + L"\\nier_fsr.json") == "{\"fsr\": true}");
    CHECK(GetFileAttributesW((saves + L"\\SlotData_2.dat").c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(read_wide(bench + L"\\run_backup\\extra\\SlotData_2.dat") == "scene save");

    // Second run with a dedicated slot already there; a save made by mistake and a new file are undone and reported.
    CHECK(write_file(saves + L"\\SlotData_2.dat", "previous scene"));
    CHECK(bench::run_safety::begin(plan, error));
    CHECK(write_file(saves + L"\\SlotData_2.dat", "scene save"));
    CHECK(write_file(saves + L"\\SlotData_0.dat", "overwritten by mistake"));
    CHECK(write_file(saves + L"\\SlotData_1.dat", "new slot"));
    CHECK(bench::run_safety::restore(plan.marker, report, error));
    CHECK(read_wide(saves + L"\\SlotData_0.dat") == "player slot");
    CHECK(read_wide(saves + L"\\SlotData_2.dat") == "previous scene");
    CHECK(GetFileAttributesW((saves + L"\\SlotData_1.dat").c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(report.unexpected.size() == 2);  // SlotData_0.dat restored, SlotData_1.dat moved aside
    CHECK(read_wide(bench + L"\\run_backup\\extra\\SlotData_1.dat") == "new slot");

    // Clean up the temporary folder (files we created only).
    for (const wchar_t* f : {L"\\saves\\SlotData_0.dat", L"\\saves\\SlotData_2.dat", L"\\saves\\SystemData.dat",
                             L"\\nier_fsr.json"}) {
        DeleteFileW((root + f).c_str());
    }
    WIN32_FIND_DATAW data;
    for (const std::wstring dir : {bench + L"\\run_backup\\extra", bench + L"\\run_backup"}) {
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &data);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + data.cFileName).c_str());
            } while (FindNextFileW(h, &data));
            FindClose(h);
        }
        RemoveDirectoryW(dir.c_str());
    }
    RemoveDirectoryW(bench.c_str());
    RemoveDirectoryW(saves.c_str());
    RemoveDirectoryW(root.c_str());
    return 0;
}

}  // namespace

// Camera paths: refused when malformed, pass through their keys, smooth between them, files of the repository valid.
int test_camera_paths(const std::string& bench_folder) {
    bench::CameraPath path;
    std::string error;
    const std::string two = "[[key]]\nt = 0\npos = [0, 1, 5]\nlook = [0, 0, 0]\n"
                            "[[key]]\nt = 2\npos = [5, 1, 0]\nlook = [0, 0, 0]\n";
    CHECK(bench::parse_camera_path(two, path, error));
    CHECK(!path.follow && path.keys.size() == 2 && path.duration() == 2);
    float pos[3], look[3];
    path.at(-1, pos, look);
    CHECK(pos[0] == 0 && pos[2] == 5);
    path.at(9, pos, look);
    CHECK(pos[0] == 5 && pos[2] == 0);
    path.at(1, pos, look);  // two keys: a straight line, middle at half time
    CHECK(std::fabs(pos[0] - 2.5f) < 1e-4f && std::fabs(pos[2] - 2.5f) < 1e-4f && look[0] == 0);
    CHECK(!bench::parse_camera_path("[[key]]\nt = 0\npos = [0, 1, 5]\nlook = [0, 0, 0]\n", path, error));  // one key
    CHECK(!bench::parse_camera_path(two + "[[key]]\nt = 2\npos = [1, 1, 1]\nlook = [0, 0, 0]\n", path, error));  // time
    CHECK(!bench::parse_camera_path(two + "[[key]]\nt = 3\npos = [0, 9, 0]\nlook = [0, 0, 0]\n", path, error));  // vertical
    CHECK(!bench::parse_camera_path("anchor = \"2b\"\n" + two, path, error));
    for (const char* name : {"orbit", "crane"}) {
        CHECK(bench::parse_camera_path(read_text(bench_folder + "/paths/" + name + ".toml"), path, error));
        CHECK(path.follow);
        float before[3] = {};
        path.at(0, before, look);
        for (double time = 1.0 / 60; time <= path.duration(); time += 1.0 / 60) {
            path.at(time, pos, look);
            const float dx = pos[0] - before[0], dy = pos[1] - before[1], dz = pos[2] - before[2];
            CHECK(dx * dx + dy * dy + dz * dz < 1.0f);  // never a jump of a metre between two frames
            before[0] = pos[0], before[1] = pos[1], before[2] = pos[2];
        }
        for (const bench::CameraKey& k : path.keys) {
            path.at(k.t, pos, look);
            CHECK(std::fabs(pos[0] - k.pos[0]) < 1e-3f && std::fabs(pos[1] - k.pos[1]) < 1e-3f);
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: bench_b2_test <tests/data/bench_states> <bench>\n");
        return 2;
    }
    if (int failed = test_screens_session1(argv[1])) return failed;
    if (int failed = test_screens_session2(argv[1])) return failed;
    if (int failed = test_toml()) return failed;
    if (int failed = test_camera_paths(argv[2])) return failed;
    if (int failed = test_actions()) return failed;
    if (int failed = test_scene_files(argv[2])) return failed;
    if (int failed = test_run_command()) return failed;
    if (int failed = test_run_safety()) return failed;
    std::printf("bench B2: screens, toml, scenes, actions, run command, safety: ok\n");
    return 0;
}
