// Benchmark overlay, offline: reads a results file back (report.cpp), draws every screen on the real GPU and checks
// keyboard navigation. Usage: bench_ui_test <font.ttf> <output dir>; the screens are written as BMP files.
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_4.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "bench/gfx.h"
#include "bench/report.h"
#include "bench/results.h"
#include "bench/ui.h"
#include "imgui.h"

#define CHECK(condition)                                               \
    do {                                                               \
        if (!(condition)) {                                            \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
            return 1;                                                  \
        }                                                              \
    } while (false)

namespace {

constexpr UINT kWidth = 1920;
constexpr UINT kHeight = 1080;

ID3D12Device* g_device = nullptr;
ID3D12CommandQueue* g_queue = nullptr;
ID3D12Resource* g_target = nullptr;
ID3D12Resource* g_readback = nullptr;
D3D12_PLACED_SUBRESOURCE_FOOTPRINT g_footprint{};

std::string make_results() {
    bench::RunResult run;
    run.run_id = "quick_20261208_1530";
    run.preset = "quick";
    run.started = "2026-12-08T15:30:00";
    run.system.gpu = "AMD Radeon RX 7900 XTX";
    run.system.driver = "32.0.13031.3015";
    run.system.display = "2560x1440 @ 165 Hz";
    run.system.os = "Windows 11 26300";
    run.settings.fsr = true;
    run.settings.upscaler = "4";
    run.settings.mode = "balanced";
    run.settings.sharpness_percent = 50;
    run.settings.frame_generation = true;
    bench::SceneResult scene;
    scene.id = "park_fireworks";
    const char* names[] = {"fireworks_static", "camera_pan"};
    for (int s = 0; s < 2; ++s) {
        bench::SegmentResult seg;
        seg.name = names[s];
        for (int i = 0; i < 2900; ++i) {
            seg.frame_ms.push_back(10.2 + 0.6 * std::sin(i * 0.05) + (i % 700 == 350 ? 14.0 : 0.0));
        }
        seg.stats.seconds = 30;
        seg.stats.frames_rendered = 2410;
        seg.stats.frames_warmup = 490;
        seg.stats.fps_mean = 97.8 - s;
        seg.stats.fps_p1_low = 85.4;
        seg.stats.fps_displayed = 195.6;
        seg.stats.frame.mean = 10.22;
        seg.stats.frame.median = 10.2;
        seg.stats.frame.p99 = 11.1;
        seg.stats.frame.p999 = 21.0;
        seg.stats.frame.max = 24.8;
        seg.stats.stutters = 4;
        seg.stats.stutters_per_min = 8;
        seg.stats.fsr_cost_ms = 2.51;
        seg.stats.vram_local_peak_mb = 6120;
        for (int i = 0; i < 24; ++i) {
            seg.sensor_series.gpu_temp_c.push_back(52 + i * 0.2);
            seg.sensor_series.gpu_core_mhz.push_back(2580 + 20 * std::sin(i * 0.7));
            seg.sensor_series.gpu_memory_mhz.push_back(2500);
            seg.sensor_series.gpu_power_percent.push_back(-1);
            seg.sensor_series.cpu_percent.push_back(45 + 6 * std::sin(i * 0.4));
            seg.sensor_series.vram_mb.push_back(5800 + 12 * i);
        }
        run.system.cpu = "Example processor 8-Core";
        run.system.cpu_threads = 16;
        run.system.ram_gb = 31.2;
        run.system.vram_total_mb = 16368;
        seg.threads.push_back({1234, "game render", 71.5});
        seg.threads.push_back({77, "", 12.0});
        scene.segments.push_back(std::move(seg));
    }
    run.scenes.push_back(std::move(scene));
    return bench::to_json(run);
}

std::vector<bench::report::History> make_history() {
    return bench::report::parse_history(
        R"([{"run_id":"old","started":"2026-12-07T10:00:00","preset":"quick","scene":"park_fireworks",
             "segment":"fireworks_static","result":"results/old.json","fps_mean":88.0,"fps_p1_low":84.9,
             "fsr":true,"upscaler":"4","mode":"quality","frame_generation":true},
            {"run_id":"old","started":"2026-12-07T10:00:00","preset":"quick","scene":"park_fireworks",
             "segment":"camera_pan","result":"results/old.json","fps_mean":104.0,"fps_p1_low":90.0,
             "fsr":true,"upscaler":"4","mode":"quality","frame_generation":true}])");
}

bool create_targets() {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_SOURCE,
                                                 nullptr, IID_PPV_ARGS(&g_target)))) {
        return false;
    }
    UINT64 size = 0;
    g_device->GetCopyableFootprints(&desc, 0, 1, 0, &g_footprint, nullptr, nullptr, &size);
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = size;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&g_readback)));
}

// Copies the target to the CPU: RGBA, premultiplied (the target was cleared transparent).
bool read_target(std::vector<unsigned char>& pixels) {
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
        FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
        return false;
    }
    D3D12_TEXTURE_COPY_LOCATION to{g_readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    to.PlacedFootprint = g_footprint;
    D3D12_TEXTURE_COPY_LOCATION from{g_target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    list->Close();
    ID3D12CommandList* lists[] = {list};
    g_queue->ExecuteCommandLists(1, lists);
    g_queue->Signal(fence, 1);
    while (fence->GetCompletedValue() < 1) Sleep(1);
    unsigned char* data = nullptr;
    if (FAILED(g_readback->Map(0, nullptr, reinterpret_cast<void**>(&data)))) return false;
    pixels.resize(size_t(kWidth) * kHeight * 4);
    for (UINT y = 0; y < kHeight; ++y) {
        memcpy(&pixels[size_t(y) * kWidth * 4], data + size_t(y) * g_footprint.Footprint.RowPitch, size_t(kWidth) * 4);
    }
    g_readback->Unmap(0, nullptr);
    fence->Release();
    list->Release();
    allocator->Release();
    return true;
}

// Composed over a blue-grey background, as the game would be behind the overlay.
bool write_bmp(const std::string& path, const std::vector<unsigned char>& pixels) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = kWidth;
    info.biHeight = -static_cast<LONG>(kHeight);
    info.biPlanes = 1;
    info.biBitCount = 32;
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + kWidth * kHeight * 4;
    std::vector<unsigned char> out(pixels.size());
    const int background[3] = {96, 112, 128};
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const int alpha = pixels[i + 3];
        for (int c = 0; c < 3; ++c) {
            const int value = pixels[i + c] + background[c] * (255 - alpha) / 255;
            out[i + 2 - c] = static_cast<unsigned char>(value > 255 ? 255 : value);
        }
        out[i + 3] = 255;
    }
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
    fwrite(&file, sizeof(file), 1, f);
    fwrite(&info, sizeof(info), 1, f);
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}

// One frame. `key` is pressed in this frame only.
bench::ui::Action frame(bench::ui::Model& model, ImGuiKey key = ImGuiKey_None, const bench::ui::Hud* hud = nullptr) {
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    if (key != ImGuiKey_None) io.AddKeyEvent(key, true);
    bench::gfx::new_frame(float(kWidth), float(kHeight));
    const bench::ui::Action action = bench::ui::draw(model);
    if (hud) bench::ui::draw_hud(*hud);
    bench::gfx::render(g_target, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
    if (key != ImGuiKey_None) io.AddKeyEvent(key, false);
    return action;
}

bench::ui::Action settle(bench::ui::Model& model, const bench::ui::Hud* hud = nullptr) {
    bench::ui::Action last = bench::ui::Action::None;
    for (int i = 0; i < 4; ++i) {
        const bench::ui::Action a = frame(model, ImGuiKey_None, hud);
        if (a != bench::ui::Action::None) last = a;
    }
    return last;
}

bench::ui::Action press(bench::ui::Model& model, ImGuiKey key) {
    bench::ui::Action action = frame(model, key);
    const bench::ui::Action later = settle(model);
    return action != bench::ui::Action::None ? action : later;
}

}  // namespace

int main(int argc, char** argv) {
    CHECK(argc == 3);
    const std::string out = argv[2];

    // Results file -> view model.
    bench::report::Run run;
    std::string error;
    CHECK(bench::report::parse_run(make_results(), run, error));
    CHECK(run.segments.size() == 2 && run.segments[1].name == "camera_pan");
    CHECK(run.segments[0].frame_ms.size() == 2410);  // warm-up removed
    CHECK(run.upscaler == "4" && run.mode == "balanced" && run.frame_generation && run.fsr);
    CHECK(run.segments[0].gpu_mean < 0 && run.segments[0].fsr_cost > 2.5 && run.segments[0].threads.size() == 2);
    CHECK(!bench::report::parse_run("{\"scenes\": 3}", run, error) && !error.empty());
    CHECK(bench::report::parse_run(make_results(), run, error));
    const std::vector<bench::report::History> history = make_history();
    CHECK(history.size() == 2 && history[0].segment == "camera_pan");  // newest first
    CHECK(bench::report::parse_history("garbage").empty());

    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_device))));
    D3D12_COMMAND_QUEUE_DESC queue{};
    CHECK(SUCCEEDED(g_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&g_queue))));
    CHECK(create_targets());

    std::vector<unsigned char> font;
    FILE* f = nullptr;
    CHECK(fopen_s(&f, argv[1], "rb") == 0 && f);
    fseek(f, 0, SEEK_END);
    font.resize(static_cast<size_t>(ftell(f)));
    fseek(f, 0, SEEK_SET);
    CHECK(fread(font.data(), 1, font.size(), f) == font.size());
    fclose(f);
    CHECK(bench::gfx::init(g_queue, DXGI_FORMAT_R8G8B8A8_UNORM, font.data(), static_cast<int>(font.size())));
    bench::ui::apply_style(float(kHeight));

    std::vector<unsigned char> pixels;
    const auto shot = [&](const char* name) {
        return read_target(pixels) && write_bmp(out + "/" + name + ".bmp", pixels);
    };

    bench::ui::Model model;
    // Home: Enter starts nothing by itself; the first button asks for confirmation.
    model.page = bench::ui::Page::Home;
    settle(model);
    CHECK(shot("home"));
    CHECK(press(model, ImGuiKey_Enter) == bench::ui::Action::AskStart);
    // Escape closes.
    CHECK(press(model, ImGuiKey_Escape) == bench::ui::Action::Close);
    // The confirmation defaults to Cancel.
    model.page = bench::ui::Page::ConfirmStart;
    model.focus = true;
    settle(model);
    CHECK(shot("confirm"));
    CHECK(press(model, ImGuiKey_Enter) == bench::ui::Action::Close);
    model.focus = true;
    settle(model);
    press(model, ImGuiKey_RightArrow);
    CHECK(press(model, ImGuiKey_Enter) == bench::ui::Action::Start);

    // Results tabs, with Tab to move between them.
    model.page = bench::ui::Page::Results;
    model.has_run = true;
    model.run = run;
    model.history = history;
    model.focus = true;
    settle(model);
    CHECK(shot("summary"));
    // A full screen of its own: opaque in the middle and in the corner.
    CHECK(read_target(pixels));
    CHECK(pixels[(size_t(kHeight / 2) * kWidth + kWidth / 2) * 4 + 3] > 200);
    CHECK(pixels[3] > 200);
    press(model, ImGuiKey_Tab);
    CHECK(model.tab == 1);
    CHECK(shot("frame_times"));
    press(model, ImGuiKey_Tab);
    CHECK(model.tab == 2);
    CHECK(shot("sensors"));
    press(model, ImGuiKey_Tab);
    CHECK(model.tab == 3);
    CHECK(shot("details"));
    press(model, ImGuiKey_Tab);
    CHECK(model.tab == 4);
    CHECK(shot("system"));
    press(model, ImGuiKey_Tab);
    CHECK(model.tab == 5);
    model.compare = 0;
    settle(model);
    CHECK(shot("history"));
    CHECK(press(model, ImGuiKey_Escape) == bench::ui::Action::Close);

    // The progress HUD alone: nothing but its corner is drawn.
    model.page = bench::ui::Page::Hidden;
    bench::ui::Hud hud;
    hud.title = "The amusement park";
    hud.segment = "fireworks_static";
    hud.fraction = 0.4f;
    hud.fps = 97.6f;
    hud.hint = "Esc: abort";
    settle(model, &hud);
    CHECK(shot("hud"));
    hud.card = true;
    hud.title = "Amusement park";
    hud.card_line = "Dusk light, foliage and haze";
    hud.act = 2;
    hud.acts = 6;
    settle(model, &hud);
    CHECK(shot("card"));
    bench::ui::Hud cover = hud;
    cover.cover = true;
    settle(model, &cover);
    CHECK(shot("cover"));
    CHECK(read_target(pixels));
    CHECK(pixels[(size_t(kHeight / 2) * kWidth + kWidth / 2) * 4 + 3] == 255);
    settle(model, &hud);
    CHECK(read_target(pixels));
    CHECK(pixels[(size_t(kHeight / 2) * kWidth + kWidth / 2) * 4 + 3] == 0);
    CHECK(pixels[(size_t(kHeight * 17 / 100 + 30) * kWidth + kWidth - 60) * 4 + 3] > 100);

    bench::gfx::shutdown();
    std::printf("ok\n");
    return 0;
}
