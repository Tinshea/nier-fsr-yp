#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "bench/overlay.h"

#include <windows.h>

#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "bench/controller.h"
#include "bench/driver.h"
#include "bench/game_state.h"
#include "bench/gfx.h"
#include "bench/input_block.h"
#include "bench/menu_press.h"
#include "bench/metrics.h"
#include "bench/overlay_font.h"
#include "bench/report.h"
#include "bench/ui.h"
#include "diag/log.h"
#include "fsr/framegen.h"
#include "fsr/list_state.h"
#include "fsr/upscaler.h"
#include "hooks/memory_pool.h"
#include "imgui.h"

namespace bench::overlay {
namespace {

ID3D12CommandQueue* g_queue = nullptr;
IDXGISwapChain* g_chain = nullptr;
std::atomic<bool> g_menu_request{false};

ui::Model g_model;
bool g_from_menu = false;
bool g_hotkey_down = false;
bool g_wait_release = false;  // ignore keys held when a screen opened
ULONGLONG g_countdown_end = 0;
std::string g_own_run;        // run id started from the overlay: its results open by themselves
bool g_failed = false;        // the overlay could not be created: logged once

// Frame generation: our UI textures, in turn.
constexpr int kTextures = 3;
ID3D12Resource* g_textures[kTextures] = {};
std::vector<ID3D12Resource*> g_retired;  // FidelityFX may still read them
UINT g_width = 0, g_height = 0;
int g_texture = 0;
bool g_registered = false;

LARGE_INTEGER g_frequency{}, g_last{};
double g_frame_ms = 0;  // smoothed, for the HUD

// Live statistics of the act being measured (HUD): every frame time of the segment, and the last few seconds for
// the curve. Present thread only.
struct Live {
    std::string segment;             // title and segment the times belong to
    std::vector<float> times;        // ms, since the segment started
    float curve[240] = {};           // last frame times, oldest first
    float average_fps = 0, low_fps = 0;
    unsigned since_stats = 0;
    // Once a second: FSR's cost and the frames generated (frame generation) over that second.
    ULONGLONG second_start = 0;
    fsr::Totals fsr_start;
    unsigned long long generated_start = 0, frames_start = 0, frames = 0;
    float fsr_ms = -1, displayed_fps = 0;
};
Live g_live;
double g_last_ms = 0;  // the last frame time, for the segment statistics

void live_frame(double ms) {
    std::copy(g_live.curve + 1, g_live.curve + 240, g_live.curve);
    g_live.curve[239] = static_cast<float>(std::min(ms, 100.0));
    ++g_live.frames;
}

void live_segment(const controller::Progress& progress, double ms) {
    const std::string key = progress.title + "|" + progress.segment;
    if (progress.fraction < 0 || key != g_live.segment) {
        g_live.segment = progress.fraction < 0 ? std::string() : key;
        g_live.times.clear();
        g_live.average_fps = g_live.low_fps = 0;
        g_live.since_stats = 0;
        if (progress.fraction < 0) return;
    }
    g_live.times.push_back(static_cast<float>(ms));
    if (++g_live.since_stats >= 30 && g_live.times.size() >= 100) {
        g_live.since_stats = 0;
        double sum = 0;
        for (float t : g_live.times) sum += t;
        std::vector<float> sorted(g_live.times);
        const size_t slowest = std::max<size_t>(1, sorted.size() / 100);
        std::nth_element(sorted.begin(), sorted.end() - slowest, sorted.end());
        double low = 0;
        for (auto it = sorted.end() - slowest; it != sorted.end(); ++it) low += *it;
        g_live.average_fps = static_cast<float>(1000.0 * g_live.times.size() / sum);
        g_live.low_fps = static_cast<float>(1000.0 * slowest / low);
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g_live.second_start >= 1000) {
        const fsr::Totals totals = fsr::totals();
        const unsigned long long generated = framegen::generated_total();
        if (g_live.second_start) {
            const double seconds = static_cast<double>(now - g_live.second_start) / 1000.0;
            const auto samples = totals.samples - g_live.fsr_start.samples;
            g_live.fsr_ms = samples ? static_cast<float>((totals.ms - g_live.fsr_start.ms) / samples) : -1;
            g_live.displayed_fps =
                static_cast<float>((g_live.frames - g_live.frames_start + generated - g_live.generated_start) / seconds);
        }
        g_live.second_start = now;
        g_live.fsr_start = totals;
        g_live.generated_start = generated;
        g_live.frames_start = g_live.frames;
    }
}

constexpr D3D12_RESOURCE_STATES kRead =
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

std::string read_file(const std::wstring& path) {
    std::string out;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return out;
    char buffer[16384];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0 && out.size() < (16u << 20);) out.append(buffer, n);
    std::fclose(f);
    return out;
}

void open(ui::Page page) {
    g_model.page = page;
    g_model.focus = true;
    g_wait_release = true;
}

// `result`: relative to the benchmark folder; empty: the latest one in the history.
void show_results(std::string result) {
    g_model.history = report::parse_history(read_file(metrics::directory() + L"history.json"));
    if (result.empty() && !g_model.history.empty()) result = g_model.history.front().result;
    g_model.has_run = false;
    if (!result.empty()) {
        std::replace(result.begin(), result.end(), '/', '\\');
        const std::wstring path = metrics::directory() + std::wstring(result.begin(), result.end());
        std::string error;
        g_model.has_run = report::parse_run(read_file(path), g_model.run, error);
        if (!g_model.has_run) diag::log("bench: cannot read %s: %s", result.c_str(), error.c_str());
    }
    g_model.tab = 0;
    g_model.segment = 0;
    g_model.compare = -1;
    open(ui::Page::Results);
}

std::string start_blocker() {
    // From the options the run closes the menus itself; elsewhere a loading screen or a cutscene must be waited out.
    const Screen screen = game_state::screen().screen();
    if (!g_from_menu && screen != Screen::World && screen != Screen::Title) {
        return "Start from the game world or from the \"Press Any Button\" title screen.";
    }
    return controller::start_blocker();
}

void show_home(bool from_menu) {
    g_from_menu = from_menu;
    g_model.start_blocked = start_blocker();
    open(ui::Page::Home);
}

bool foreground() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

bool down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XINPUT_GAMEPAD gamepad() {
    static XInputGetStateFn get = [] {
        const HMODULE library = LoadLibraryW(L"xinput1_4.dll");
        return library ? reinterpret_cast<XInputGetStateFn>(GetProcAddress(library, "XInputGetState")) : nullptr;
    }();
    XINPUT_STATE state{};
    return get && get(0, &state) == ERROR_SUCCESS ? state.Gamepad : XINPUT_GAMEPAD{};
}

bool confirm_keys_held() {
    const XINPUT_GAMEPAD pad = gamepad();
    return down(VK_RETURN) || down(VK_ESCAPE) || down(VK_SPACE) || down(VK_LBUTTON) ||
           (pad.wButtons & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B)) != 0;
}

void feed_input(float width, float height) {
    ImGuiIO& io = ImGui::GetIO();
    const bool listen = g_model.page != ui::Page::Hidden && foreground();
    if (g_wait_release && !confirm_keys_held()) g_wait_release = false;
    const bool keys = listen && !g_wait_release;
    struct Key {
        int virtual_key;
        ImGuiKey key;
    };
    static const Key kKeys[] = {{VK_UP, ImGuiKey_UpArrow},     {VK_DOWN, ImGuiKey_DownArrow},
                                {VK_LEFT, ImGuiKey_LeftArrow}, {VK_RIGHT, ImGuiKey_RightArrow},
                                {VK_RETURN, ImGuiKey_Enter},   {VK_ESCAPE, ImGuiKey_Escape},
                                {VK_TAB, ImGuiKey_Tab},        {VK_SPACE, ImGuiKey_Space}};
    for (const Key& k : kKeys) io.AddKeyEvent(k.key, keys && down(k.virtual_key));
    struct Button {
        WORD mask;
        ImGuiKey key;
    };
    static const Button kButtons[] = {
        {XINPUT_GAMEPAD_DPAD_UP, ImGuiKey_GamepadDpadUp},        {XINPUT_GAMEPAD_DPAD_DOWN, ImGuiKey_GamepadDpadDown},
        {XINPUT_GAMEPAD_DPAD_LEFT, ImGuiKey_GamepadDpadLeft},    {XINPUT_GAMEPAD_DPAD_RIGHT, ImGuiKey_GamepadDpadRight},
        {XINPUT_GAMEPAD_A, ImGuiKey_GamepadFaceDown},            {XINPUT_GAMEPAD_B, ImGuiKey_GamepadFaceRight},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, ImGuiKey_GamepadL1},      {XINPUT_GAMEPAD_RIGHT_SHOULDER, ImGuiKey_GamepadR1}};
    const XINPUT_GAMEPAD pad = gamepad();
    for (const Button& b : kButtons) io.AddKeyEvent(b.key, keys && (pad.wButtons & b.mask) != 0);

    POINT cursor{};
    RECT client{};
    const HWND window = metrics::window();
    if (listen && window && GetCursorPos(&cursor) && ScreenToClient(window, &cursor) && GetClientRect(window, &client) &&
        client.right > 0 && client.bottom > 0) {
        io.AddMousePosEvent(cursor.x * width / client.right, cursor.y * height / client.bottom);
        io.AddMouseButtonEvent(0, keys && down(VK_LBUTTON));
        if (const float wheel = input_block::take_wheel(); wheel != 0) io.AddMouseWheelEvent(0, wheel);
    }
    io.MouseDrawCursor = listen;  // the game hides the system cursor
    io.DeltaTime = static_cast<float>(std::clamp(g_frame_ms / 1000.0, 0.001, 0.1));
}

bool create_textures(ID3D12Device* device, UINT width, UINT height) {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (ID3D12Resource*& texture : g_textures) {
        if (texture) g_retired.push_back(texture);
        texture = nullptr;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, kRead, nullptr,
                                                   IID_PPV_ARGS(&texture)))) {
            return false;
        }
    }
    g_width = width;
    g_height = height;
    return true;
}

bool prepare(const DXGI_SWAP_CHAIN_DESC& desc) {
    if (g_failed || !g_queue) return false;
    const bool generating = framegen::has_swap_chain();
    if (!gfx::ready()) {
        const FontData font = overlay_font();
        if (!gfx::init(g_queue, generating ? DXGI_FORMAT_R8G8B8A8_UNORM : desc.BufferDesc.Format, font.data, font.size)) {
            g_failed = true;
            diag::log("bench: the overlay could not be created");
            return false;
        }
        diag::log("bench: overlay created (%ux%u, %s)", desc.BufferDesc.Width, desc.BufferDesc.Height,
                  generating ? "composed by FidelityFX" : "drawn on the back buffer");
    }
    static UINT styled = 0;
    if (styled != desc.BufferDesc.Height) {
        styled = desc.BufferDesc.Height;
        ui::apply_style(static_cast<float>(styled));
    }
    if (generating && (g_width != desc.BufferDesc.Width || g_height != desc.BufferDesc.Height)) {
        ID3D12Device* device = nullptr;
        const bool ok = SUCCEEDED(g_queue->GetDevice(IID_PPV_ARGS(&device))) &&
                        create_textures(device, desc.BufferDesc.Width, desc.BufferDesc.Height);
        if (device) device->Release();
        if (!ok) {
            g_failed = true;
            diag::log("bench: the overlay textures could not be created");
            return false;
        }
    }
    return true;
}

void present_frame(IDXGISwapChain* chain) {
    if (framegen::has_swap_chain()) {
        g_texture = (g_texture + 1) % kTextures;
        if (gfx::render(g_textures[g_texture], kRead, true)) {
            framegen::set_overlay(g_textures[g_texture]);
            g_registered = true;
        }
        return;
    }
    IDXGISwapChain3* chain3 = nullptr;
    ID3D12Resource* back = nullptr;
    if (SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&chain3))) &&
        SUCCEEDED(chain3->GetBuffer(chain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)))) {
        gfx::render(back, D3D12_RESOURCE_STATE_PRESENT, false);
    } else {
        gfx::discard();
    }
    if (back) back->Release();
    if (chain3) chain3->Release();
}

void hotkey() {
    const bool pressed = foreground() && down(VK_CONTROL) && down(VK_F10);
    if (pressed && !g_hotkey_down && !controller::running()) {
        if (g_countdown_end) {
            g_countdown_end = 0;
        } else if (g_model.page == ui::Page::Hidden) {
            show_home(false);
        } else {
            g_model.page = ui::Page::Hidden;
        }
    }
    g_hotkey_down = pressed;
}

void outcome() {
    controller::Outcome result;
    if (!controller::take_outcome(result) || result.run_id != g_own_run) return;
    g_own_run.clear();
    if (!result.result.empty()) {
        show_results(result.result);
    } else {
        g_model.message_title = "The benchmark did not run";
        g_model.message = result.message + " (" + result.code + ")";
        open(ui::Page::Message);
    }
}

void start_run() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char id[48];
    std::snprintf(id, sizeof(id), "show_%04u%02u%02u_%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    Command command;
    command.kind = Command::Kind::Run;
    command.run_id = id;
    command.preset = "show";
    g_own_run = id;
    controller::on_command(command);
}

void act(ui::Action action) {
    switch (action) {
        case ui::Action::None:
            break;
        case ui::Action::AskStart:
            // Nothing to lose on the title screen: the button starts at once.
            if (game_state::screen().screen() == Screen::Title) {
                g_model.page = ui::Page::Hidden;
                g_countdown_end = GetTickCount64() + 3000;
            } else {
                open(ui::Page::ConfirmStart);
            }
            break;
        case ui::Action::Start:
            g_model.page = ui::Page::Hidden;
            g_countdown_end = GetTickCount64() + 3000;
            break;
        case ui::Action::ShowResults:
            show_results({});
            break;
        case ui::Action::Close:
            // From the confirmation, "Cancel" goes back to the first screen.
            if (g_model.page == ui::Page::ConfirmStart) {
                show_home(g_from_menu);
            } else {
                g_model.page = ui::Page::Hidden;
            }
            break;
    }
}

}  // namespace

void on_swap_chain(ID3D12CommandQueue* queue, IDXGISwapChain* chain) {
    g_queue = queue;  // the game's queue lives as long as the game
    g_chain = chain;
}

void open_from_menu() { g_menu_request = true; }

void on_present(IDXGISwapChain* chain) {
    if (chain != g_chain) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (!g_frequency.QuadPart) QueryPerformanceFrequency(&g_frequency);
    if (g_last.QuadPart) {
        const double ms = 1000.0 * static_cast<double>(now.QuadPart - g_last.QuadPart) /
                          static_cast<double>(g_frequency.QuadPart);
        g_frame_ms = g_frame_ms > 0 ? g_frame_ms * 0.95 + std::min(ms, 100.0) * 0.05 : ms;
        live_frame(ms);
        g_last_ms = ms;
    }
    g_last = now;

    hotkey();
    const controller::Progress progress = controller::progress();
    if (g_last_ms > 0) live_segment(progress, g_last_ms);
    // The row of the options is a button: the press starts it (outside the title, after a confirmation).
    // The two buttons of the options page. The run closes the game's menus itself.
    switch (menu_press::poll(!progress.active && g_model.page == ui::Page::Hidden && !g_countdown_end)) {
        case menu_press::Button::Start:
            g_countdown_end = GetTickCount64() + 1500;
            break;
        case menu_press::Button::Results:
            show_results({});
            break;
        case menu_press::Button::None:
            break;
    }
    if (progress.active) {
        g_model.page = ui::Page::Hidden;  // never over a run, and its input must reach the game
        g_menu_request = false;
        g_countdown_end = 0;
    } else {
        outcome();
        if (g_menu_request.exchange(false)) show_home(true);
        if (g_model.page == ui::Page::Home) g_model.start_blocked = start_blocker();  // the title blinks at times
    }
    if (g_countdown_end && GetTickCount64() >= g_countdown_end && !confirm_keys_held()) {
        g_countdown_end = 0;
        start_run();
    }

    // The game gets its input back only once the keys that closed the screen are released.
    const bool wants_block = g_model.page != ui::Page::Hidden || g_countdown_end != 0;
    if (wants_block) {
        input_block::set(metrics::window(), true);
    } else if (input_block::blocked() && !confirm_keys_held()) {
        input_block::set(metrics::window(), false);
    }

    const bool visible = g_model.page != ui::Page::Hidden || g_countdown_end != 0 || progress.active;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (!visible || FAILED(chain->GetDesc(&desc))) {
        if (g_registered) {
            framegen::set_overlay(nullptr);
            g_registered = false;
        }
        return;
    }
    const list_state::Ours ours;  // our command lists are not the game's
    if (!prepare(desc)) {
        g_model.page = ui::Page::Hidden;
        input_block::set(metrics::window(), false);
        return;
    }
    const float width = static_cast<float>(desc.BufferDesc.Width);
    const float height = static_cast<float>(desc.BufferDesc.Height);
    feed_input(width, height);
    gfx::new_frame(width, height);
    const ui::Action action = ui::draw(g_model);
    if (progress.active || g_countdown_end) {
        ui::Hud hud;
        if (progress.active) {
            hud.title = progress.title;
            hud.segment = progress.segment;
            hud.fraction = progress.fraction;
            hud.fps = g_frame_ms > 0 ? static_cast<float>(1000.0 / g_frame_ms) : 0;
            hud.hint = "Esc: abort";
            // The curtain only hides what shows nothing: it stays while the act loads and the game draws no 3D
            // scene, and lifts over half a second as soon as it draws one (ten frames in a row, not to flicker).
            constexpr double kFadeMs = 500;
            static ULONGLONG covered_at = 0;
            static int scene_frames = 10, blank_frames = 0;
            const bool scene = game_state::last().camera;
            scene_frames = scene ? scene_frames + 1 : 0;
            blank_frames = scene ? 0 : blank_frames + 1;
            static bool covering = false;
            if (!progress.loading) {
                covering = false;
            } else if (blank_frames >= 10) {
                covering = true;
            } else if (scene_frames >= 10) {
                covering = false;
            }
            if (covering) covered_at = GetTickCount64();
            const double since = static_cast<double>(GetTickCount64() - covered_at);
            hud.cover = covered_at && since < kFadeMs;
            hud.cover_alpha = covering ? 1.0f : static_cast<float>(1 - since / kFadeMs);
            if (progress.fraction >= 0) {
                double temp, mhz, video, cpu;
                metrics::live_sensors(temp, mhz, video, cpu);
                char line[128] = {};
                if (temp >= 0 && video >= 0) {
                    std::snprintf(line, sizeof(line), "GPU %.0f C  %.0f MHz  VRAM %.1f GB  CPU %.0f %%", temp, mhz,
                                  video / 1024, cpu < 0 ? 0 : cpu);
                }
                hud.sensors = line;
            }
            if (progress.fraction >= 0) {
                hud.curve = g_live.curve;
                hud.curve_count = 240;
                hud.frame_ms = static_cast<float>(g_frame_ms);
                hud.average_fps = g_live.average_fps;
                hud.low_fps = g_live.low_fps;
                hud.displayed_fps = g_live.displayed_fps;
                hud.fsr_ms = g_live.fsr_ms;
                if (hooks::memory_pool::enabled()) {
                    const auto pool = hooks::memory_pool::stats();
                    char line[96];
                    std::snprintf(line, sizeof(line), "Memory pool: %.1f GB in use, %llu placed", pool.used_mb / 1024,
                                  pool.placed);
                    hud.pool = line;
                }
            }
            hud.card_line = progress.card;
            hud.act = progress.act;
            hud.acts = progress.acts;
        } else {
            const ULONGLONG tick = GetTickCount64();
            const ULONGLONG left = g_countdown_end > tick ? (g_countdown_end - tick + 999) / 1000 : 0;
            hud.title = "Starting in " + std::to_string(left) + " s";
            hud.segment = "Let go of the keyboard, mouse and gamepad.";
            hud.hint = "Ctrl+F10: cancel";
        }
        ui::draw_hud(hud);
    }
    present_frame(chain);
    act(action);
}

}  // namespace bench::overlay
