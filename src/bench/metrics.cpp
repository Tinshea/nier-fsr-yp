#include "bench/metrics.h"
#include "bench/screen_pacing.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bench/gpu_timer.h"
#include "capture/pipeline_clock.h"
#include "bench/json.h"
#include "bench/results.h"
#include "bench/stats.h"
#include "bench/system_info.h"
#include "diag/log.h"
#include "diag/file_watch.h"
#include "fsr/framegen.h"
#include "fsr/upscaler.h"

namespace bench::metrics {
namespace {

constexpr unsigned kCheckEvery = 30;     // Presents between two looks at command.json
std::atomic<double> g_live_temp{-1}, g_live_mhz{-1}, g_live_video{-1}, g_live_cpu{-1};
constexpr double kUncappedFps = 62.0;    // above this, the 60 FPS cap is over
constexpr int kUncappedSeconds = 3;      // ...for this many consecutive seconds
constexpr double kMaxExtraWarmupMs = 4000;  // warm-up made longer at most this much while the 60 FPS cap is on
constexpr size_t kMaxFrames = 300000;    // about 25 minutes at 200 FPS

std::wstring bench_dir() { return diag::directory() + L"nier_fsr_bench\\"; }

void ensure_dirs() {
    CreateDirectoryW(bench_dir().c_str(), nullptr);
    CreateDirectoryW((bench_dir() + L"results").c_str(), nullptr);
}

std::wstring wide(const std::string& text) {
    if (text.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string read_small(const std::wstring& path) {
    std::string text;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") == 0 && file) {
        char buffer[4096];
        size_t n = 0;
        while ((n = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536) {
            text.append(buffer, n);
        }
        std::fclose(file);
    }
    return text;
}

// Write then rename: a reader never sees half a file.
bool write_atomic(const std::wstring& path, const std::string& text) {
    const std::wstring tmp = path + L".tmp";
    FILE* file = nullptr;
    if (_wfopen_s(&file, tmp.c_str(), L"wb") != 0 || !file) {
        return false;
    }
    const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    std::fclose(file);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

void write_status(const std::string& state, const std::string& run_id, const std::string& result = "",
                  const std::string& code = "", const std::string& message = "") {
    json::Writer w;
    w.begin_object().string("state", state).string("run_id", run_id).string("result", result).string("code", code)
        .string("message", message).end_object();
    if (!write_atomic(bench_dir() + L"status.json", w.text())) {
        diag::log("bench: cannot write status.json");
    }
}

std::string now_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &t);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S", &local);
    return text;
}

double qpc_ms(LONGLONG ticks) {
    static const LONGLONG frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    return 1000.0 * static_cast<double>(ticks) / static_cast<double>(frequency);
}

// --- sampler thread: system information at start, memory every second, CPU per thread -------------------------

class Sampler {
public:
    Sampler(ID3D12CommandQueue* queue, HWND window, unsigned width, unsigned height) {
        if (queue) {
            queue->AddRef();
        }
        thread_ = std::thread([this, queue, window, width, height] { run(queue, window, width, height); });
    }
    ~Sampler() { finish(); }

    void start_measuring() {
        const std::lock_guard lock(mutex_);
        measuring_ = true;
        changed_.notify_all();
    }

    void finish() {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
            changed_.notify_all();
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    // Valid after finish().
    SystemInfo info;
    Settings current;
    std::vector<double> local_mb, nonlocal_mb, private_mb;
    std::vector<ThreadCpu> threads;
    std::vector<system::Memory> sensors;  // one a second

private:
    void run(ID3D12CommandQueue* queue, HWND window, unsigned width, unsigned height) {
        ID3D12Device* device = nullptr;
        if (queue) {
            queue->GetDevice(IID_PPV_ARGS(&device));
            queue->Release();
        }
        IDXGIAdapter3* adapter = system::adapter_of(device);
        if (device) device->Release();
        current = system::settings();
        info = system::collect(adapter, window, width, height);

        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return measuring_ || stop_; });
        std::vector<system::ThreadTime> before;
        auto t0 = std::chrono::steady_clock::now();
        if (measuring_ && !stop_) {
            lock.unlock();
            before = system::thread_times();
            system::memory(adapter);  // starts the CPU load measurement
            t0 = std::chrono::steady_clock::now();
            lock.lock();
        }
        while (!stop_) {
            changed_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; });
            lock.unlock();
            const system::Memory m = system::memory(adapter);
            lock.lock();
            sensors.push_back(m);
            g_live_temp = m.gpu_temp_c;
            g_live_mhz = m.gpu_core_mhz;
            g_live_video = m.local_mb;
            g_live_cpu = m.cpu_percent;
            if (m.local_mb >= 0) local_mb.push_back(m.local_mb);
            if (m.nonlocal_mb >= 0) nonlocal_mb.push_back(m.nonlocal_mb);
            if (m.private_mb >= 0) private_mb.push_back(m.private_mb);
        }
        lock.unlock();
        if (!before.empty()) {
            const auto wall = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0);
            threads = system::busiest(before, system::thread_times(), static_cast<unsigned long long>(wall.count() / 100), 8);
        }
        if (adapter) adapter->Release();
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    bool measuring_ = false;
    bool stop_ = false;
    std::thread thread_;
};

// --- one segment -----------------------------------------------------------------------------------------------

enum class State { Idle, WaitingUncap, Recording };

struct Segment {
    Command command;
    std::string started;
    LONGLONG wait_begin = 0;
    double waited_s = 0;
    std::string uncap = "not_waited";
    // 60 FPS cap detection: one-second windows.
    double window_ms = 0;
    unsigned window_frames = 0;
    int uncapped_seconds = 0;
    // Recording.
    std::vector<double> frame_ms;
    std::vector<double> gpu_ms;
    std::vector<double> game_ms;     // from the return of the previous Present to this one: the game's own work
    std::vector<double> present_ms;  // inside the previous Present (and frame generation): waiting for the GPU
    std::vector<double> pipeline_ms;  // time the game spent creating pipelines (any thread) during the frame
    std::vector<unsigned> pipelines;  // pipelines created during the frame
    unsigned long long first_present = 0;
    double elapsed_ms = 0;
    bool measuring = false;  // warm-up over
    double warmup_ms = 0;    // real length of the warm-up: the one asked, longer if the 60 FPS cap was still on
    fsr::Totals fsr_at_measure;
    unsigned long long generated_at_measure = 0;
    std::unique_ptr<Sampler> sampler;
    SegmentSink sink;  // controller segment: the result goes there, not to a file
};

State g_state = State::Idle;
std::unique_ptr<Segment> g_segment;
LONGLONG g_last = 0;
LONGLONG g_returned = 0;  // end of the previous real Present
uint64_t g_pipelines_seen = 0, g_pipeline_ticks_seen = 0;
unsigned long long g_presents = 0;
std::atomic<ID3D12CommandQueue*> g_queue{nullptr};
HWND g_window = nullptr;
unsigned g_width = 0, g_height = 0;
std::string g_last_bad_command;
void (*g_observer)(double) = nullptr;
void (*g_run_handler)(const Command&) = nullptr;
std::mutex g_history_mutex;

void append_history(const RunResult& run, const std::string& scene, const SegmentResult& seg,
                    const std::wstring& result_path) {
    const std::lock_guard lock(g_history_mutex);
    const std::wstring path = bench_dir() + L"history.json";
    json::Value history;
    if (!json::parse(read_small(path), history) || history.type != json::Value::Type::Array) {
        history = json::Value{};
        history.type = json::Value::Type::Array;
    }
    json::Writer w;
    w.begin_array();
    for (const json::Value& item : history.array) {
        write_value(w, nullptr, item);
    }
    w.begin_object().string("run_id", run.run_id).string("started", run.started).string("preset", run.preset)
        .string("scene", scene).string("segment", seg.name)
        .string("result", system::utf8(result_path.substr(bench_dir().size())))
        .number("fps_mean", seg.stats.fps_mean, 2).number("fps_p1_low", seg.stats.fps_p1_low, 2)
        .boolean("fsr", run.settings.fsr).string("upscaler", run.settings.upscaler).string("mode", run.settings.mode)
        .boolean("frame_generation", run.settings.frame_generation).end_object();
    w.end_array();
    write_atomic(path, w.text() + "\n");
}

bool write_run_file(const RunResult& run, std::string& relative) {
    ensure_dirs();
    std::wstring path = bench_dir() + L"results\\" + wide(run.run_id) + L".json";
    for (int n = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && n < 1000; ++n) {
        path = bench_dir() + L"results\\" + wide(run.run_id) + L"_" + std::to_wstring(n) + L".json";
    }
    relative = system::utf8(path.substr(bench_dir().size()));
    if (!write_atomic(path, to_json(run))) {
        diag::log("bench: cannot write %ls", path.c_str());
        return false;
    }
    for (const SceneResult& scene : run.scenes) {
        for (const SegmentResult& seg : scene.segments) {
            append_history(run, scene.id, seg, path);
        }
    }
    return true;
}

// Off the Present thread: statistics, JSON, files.
void finish_segment(std::unique_ptr<Segment> seg, std::string abort_code, std::string abort_message) {
    seg->sampler->finish();
    RunResult run;
    run.run_id = seg->command.run_id;
    run.started = seg->started;
    run.system = seg->sampler->info;
    run.settings = seg->sampler->current;
    if (!abort_code.empty()) {
        run.aborted_code = abort_code;
        run.aborted_message = abort_message;
    }

    SegmentData data;
    data.frame_ms = std::move(seg->frame_ms);
    data.gpu_ms = std::move(seg->gpu_ms);
    data.game_ms = std::move(seg->game_ms);
    data.present_ms = std::move(seg->present_ms);
    data.pipeline_ms = std::move(seg->pipeline_ms);
    data.pipelines = std::move(seg->pipelines);
    // The microsecond taken off keeps rounding from moving one more frame into the warm-up.
    data.warmup_s = seg->measuring && seg->warmup_ms > 0 ? (seg->warmup_ms - 0.001) / 1000.0 : seg->command.warmup_s;
    data.frame_generation = run.settings.frame_generation;
    const fsr::Totals fsr_end = fsr::totals();
    if (seg->measuring && fsr_end.samples > seg->fsr_at_measure.samples) {
        data.fsr_cost_ms = (fsr_end.ms - seg->fsr_at_measure.ms) /
                           static_cast<double>(fsr_end.samples - seg->fsr_at_measure.samples);
    }
    if (seg->measuring) {
        data.generated = framegen::generated_total() - seg->generated_at_measure;
        data.screen_ms = screen_pacing::take();
    }
    data.vram_local_mb = seg->sampler->local_mb;
    data.vram_nonlocal_mb = seg->sampler->nonlocal_mb;
    data.process_private_mb = seg->sampler->private_mb;

    SegmentResult result;
    result.name = seg->command.name;
    result.variant = seg->command.variant;
    result.stats = compute(data);
    result.frame_ms = data.frame_ms;
    result.gpu_ms = data.gpu_ms;
    result.game_ms = data.game_ms;
    result.present_ms = data.present_ms;
    result.pipeline_ms = data.pipeline_ms;
    result.pipelines = data.pipelines;
    result.uncap = seg->uncap;
    result.waited_uncap_s = seg->waited_s;
    result.threads = seg->sampler->threads;
    const auto mean = [&](double system::Memory::* field, bool highest) {
        double sum = 0, top = -1;
        unsigned n = 0;
        for (const system::Memory& sample : seg->sampler->sensors) {
            if (sample.*field >= 0) {
                sum += sample.*field;
                top = (std::max)(top, sample.*field);
                ++n;
            }
        }
        return !n ? -1.0 : highest ? top : sum / n;
    };
    result.gpu_temp_c = mean(&system::Memory::gpu_temp_c, true);
    result.gpu_core_mhz = mean(&system::Memory::gpu_core_mhz, false);
    result.gpu_memory_mhz = mean(&system::Memory::gpu_memory_mhz, false);
    result.gpu_power_percent = mean(&system::Memory::gpu_power_percent, false);
    result.cpu_percent = mean(&system::Memory::cpu_percent, false);
    for (const system::Memory& sample : seg->sampler->sensors) {
        SensorSeries& out = result.sensor_series;
        out.gpu_temp_c.push_back(sample.gpu_temp_c);
        out.gpu_core_mhz.push_back(sample.gpu_core_mhz);
        out.gpu_memory_mhz.push_back(sample.gpu_memory_mhz);
        out.gpu_power_percent.push_back(sample.gpu_power_percent);
        out.cpu_percent.push_back(sample.cpu_percent);
        out.vram_mb.push_back(sample.local_mb);
        out.io_read_mb.push_back(sample.io_read_mb);
    }
    const SegmentStats& s = result.stats;
    if (seg->sink) {
        diag::log("bench: segment \"%s\": %u frames in %.1f s (+%u warm-up), %.1f FPS, 1%% low %.1f, %u stutters, "
                  "GPU %.2f ms, FSR %.2f ms%s%s",
                  result.name.c_str(), s.frames_rendered, s.seconds, s.frames_warmup, s.fps_mean, s.fps_p1_low,
                  s.stutters, s.gpu.mean, s.fsr_cost_ms, abort_code.empty() ? "" : ", stopped: ", abort_code.c_str());
        seg->sink(SegmentDone{std::move(result), run.system, run.settings, abort_code});
        return;
    }
    run.scenes.push_back({seg->command.scene, -1, {result}});
    std::string relative;
    if (!write_run_file(run, relative)) {
        write_status("error", run.run_id, "", "E_RESULTS_WRITE", "cannot write the results file");
        return;
    }
    diag::log("bench: segment \"%s\" written to %s: %u frames in %.1f s (+%u warm-up), %.1f FPS, 1%% low %.1f, "
              "0.1%% low %.1f, %u stutters, GPU %.2f ms (%u frames), FSR %.2f ms, VRAM peak %.0f MB%s",
              result.name.c_str(), relative.c_str(), s.frames_rendered, s.seconds, s.frames_warmup, s.fps_mean,
              s.fps_p1_low, s.fps_p01_low, s.stutters, s.gpu.mean, s.gpu.count, s.fsr_cost_ms, s.vram_local_peak_mb,
              abort_code.empty() ? "" : " (aborted)");
    write_status(abort_code.empty() ? "done" : "aborted", run.run_id, relative, abort_code, abort_message);
}

void end_segment(const std::string& code = "", const std::string& message = "") {
    gpu_timer::stop();
    g_state = State::Idle;
    diag::log("bench: segment \"%s\" ended at Present #%llu (%zu frames recorded)%s%s",
              g_segment->command.name.c_str(), g_presents, g_segment->frame_ms.size(), code.empty() ? "" : ": ",
              code.c_str());
    std::thread(finish_segment, std::move(g_segment), code, message).detach();
}

void begin_recording(const char* uncap) {
    Segment& seg = *g_segment;
    seg.uncap = uncap;
    seg.frame_ms.reserve(static_cast<size_t>((seg.command.duration_s + seg.command.warmup_s) * 250));
    seg.gpu_ms.reserve(seg.frame_ms.capacity());
    seg.game_ms.reserve(seg.frame_ms.capacity());
    seg.present_ms.reserve(seg.frame_ms.capacity());
    seg.pipeline_ms.reserve(seg.frame_ms.capacity());
    seg.pipelines.reserve(seg.frame_ms.capacity());
    seg.first_present = g_presents + 1;  // the next frame is the first recorded one
    seg.measuring = seg.command.warmup_s <= 0;
    if (seg.measuring) {
        seg.fsr_at_measure = fsr::totals();
        seg.generated_at_measure = framegen::generated_total();
        seg.sampler->start_measuring();
    }
    g_state = State::Recording;
    if (!gpu_timer::start(g_queue.load())) {
        diag::log("bench: no GPU time for this segment");
    }
    write_status("recording", seg.command.run_id);
    diag::log("bench: segment \"%s\" recording from Present #%llu (60 FPS cap: %s, waited %.1f s)",
              seg.command.name.c_str(), seg.first_present, uncap, seg.waited_s);
}

void take_command() {
    const std::wstring path = bench_dir() + L"command.json";
    if (!diag::file_watch::exists(path)) {
        return;  // known without touching the disk (diag::file_watch)
    }
    const std::string text = read_small(path);
    if (!DeleteFileW(path.c_str())) {
        if (text == g_last_bad_command) {
            return;  // could not delete it: do not run the same command twice
        }
        g_last_bad_command = text;
    }
    Command command;
    std::string code, message;
    if (!parse_command(text, command, code, message)) {
        diag::log("bench: command refused: %s: %s", code.c_str(), message.c_str());
        write_status("error", "", "", code, message);
        return;
    }
    if (command.kind == Command::Kind::Run) {
        if (!g_run_handler) {
            write_status("error", command.run_id, "", "E_CONFIG_KEY", "this build has no benchmark controller");
        } else {
            g_run_handler(command);
        }
        return;
    }
    if (command.kind == Command::Kind::Abort) {
        if (g_run_handler) {
            g_run_handler(command);  // stops a run (and its segment)
        }
        if (g_state != State::Idle) {
            end_segment("E_ABORTED", "abort command");
        }
        return;
    }
    if (g_state != State::Idle) {
        write_status("error", command.run_id, "", "E_BUSY", "a segment is already running");
        return;
    }
    ensure_dirs();
    auto seg = std::make_unique<Segment>();
    seg->command = command;
    seg->started = now_iso();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    seg->wait_begin = now.QuadPart;
    seg->sampler = std::make_unique<Sampler>(g_queue.load(), g_window, g_width, g_height);
    g_segment = std::move(seg);
    diag::log("bench: command taken at Present #%llu: segment \"%s\" (%s), %.1f s + %.1f s warm-up", g_presents,
              command.name.c_str(), command.run_id.c_str(), command.duration_s, command.warmup_s);
    if (command.wait_uncapped) {
        g_state = State::WaitingUncap;
        write_status("waiting_uncap", command.run_id);
    } else {
        begin_recording("not_waited");
    }
}

}  // namespace

void on_swap_chain(ID3D12CommandQueue* queue, IDXGISwapChain* chain) {
    g_queue = queue;  // the queue lives as long as the game's swap chain
    DXGI_SWAP_CHAIN_DESC desc{};
    if (chain && SUCCEEDED(chain->GetDesc(&desc))) {
        g_window = desc.OutputWindow;
        g_width = desc.BufferDesc.Width;
        g_height = desc.BufferDesc.Height;
    }
}

void on_execute(ID3D12CommandQueue* queue) { gpu_timer::on_execute(queue); }

void after_present() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_returned = now.QuadPart;
}

void set_frame_observer(void (*observer)(double ms)) { g_observer = observer; }

void set_run_handler(void (*handler)(const Command& command)) { g_run_handler = handler; }

bool start_segment(const Command& command, SegmentSink sink) {
    if (g_state != State::Idle) {
        return false;
    }
    ensure_dirs();
    auto seg = std::make_unique<Segment>();
    seg->command = command;
    seg->started = now_iso();
    seg->sink = std::move(sink);
    seg->sampler = std::make_unique<Sampler>(g_queue.load(), g_window, g_width, g_height);
    g_segment = std::move(seg);
    begin_recording("not_waited");
    return true;
}

void live_sensors(double& gpu_temp_c, double& gpu_mhz, double& video_mb, double& cpu_percent) {
    gpu_temp_c = g_live_temp;
    gpu_mhz = g_live_mhz;
    video_mb = g_live_video;
    cpu_percent = g_live_cpu;
}

bool segment_running() { return g_state != State::Idle; }

void abort_segment(const std::string& code, const std::string& message) {
    if (g_state != State::Idle) {
        end_segment(code, message);
    }
}

bool write_run(const RunResult& run, std::string& relative_path) { return write_run_file(run, relative_path); }

void status(const std::string& state, const std::string& run_id, const std::string& result, const std::string& code,
            const std::string& message) {
    write_status(state, run_id, result, code, message);
}

HWND window() { return g_window; }

std::wstring directory() { return bench_dir(); }

void on_present() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double ms = g_last ? qpc_ms(now.QuadPart - g_last) : 0;
    const double game = g_returned > g_last ? qpc_ms(now.QuadPart - g_returned) : -1;
    const double waited = g_returned > g_last && g_last ? qpc_ms(g_returned - g_last) : -1;
    g_last = now.QuadPart;
    const uint64_t created = capture::pipeline_clock::created.load(std::memory_order_relaxed);
    const uint64_t ticks = capture::pipeline_clock::ticks.load(std::memory_order_relaxed);
    const unsigned new_pipelines = static_cast<unsigned>(created - g_pipelines_seen);
    const double pipeline_time = qpc_ms(static_cast<LONGLONG>(ticks - g_pipeline_ticks_seen));
    g_pipelines_seen = created;
    g_pipeline_ticks_seen = ticks;
    ++g_presents;
    if (g_observer) {
        g_observer(ms);
    }
    if (g_presents % kCheckEvery == 0) {
        take_command();
    }
    if (g_state == State::Idle || ms <= 0) {
        return;
    }
    Segment& seg = *g_segment;

    if (g_state == State::WaitingUncap) {
        seg.waited_s = qpc_ms(now.QuadPart - seg.wait_begin) / 1000.0;
        seg.window_ms += ms;
        ++seg.window_frames;
        if (seg.window_ms >= 1000.0) {
            const double fps = 1000.0 * seg.window_frames / seg.window_ms;
            seg.uncapped_seconds = fps > kUncappedFps ? seg.uncapped_seconds + 1 : 0;
            seg.window_ms = 0;
            seg.window_frames = 0;
        }
        if (seg.uncapped_seconds >= kUncappedSeconds) {
            begin_recording("detected");
        } else if (seg.waited_s >= seg.command.uncap_timeout_s) {
            begin_recording("timeout");
        }
        return;
    }

    // Recording.
    gpu_timer::on_present(g_presents);
    if (g_presents >= seg.first_present && seg.frame_ms.size() < kMaxFrames) {
        seg.frame_ms.push_back(ms);
        seg.gpu_ms.push_back(-1.0);
        seg.game_ms.push_back(game);
        seg.present_ms.push_back(waited);
        seg.pipeline_ms.push_back(pipeline_time);
        seg.pipelines.push_back(new_pipelines);
        seg.elapsed_ms += ms;
    }
    static std::vector<std::pair<unsigned long long, double>> ready;
    ready.clear();
    gpu_timer::take(ready);
    for (const auto& [frame, gpu] : ready) {
        if (frame >= seg.first_present && frame - seg.first_present < seg.gpu_ms.size()) {
            seg.gpu_ms[static_cast<size_t>(frame - seg.first_present)] = gpu;
        }
    }
    // The segment still ends at the same time: a longer warm-up only leaves the capped frames out of the figures.
    const double asked_ms = seg.command.warmup_s * 1000.0;
    if (!seg.measuring && seg.elapsed_ms >= asked_ms &&
        (seg.elapsed_ms >= asked_ms + (std::min)(kMaxExtraWarmupMs, seg.command.duration_s * 500.0) ||
         !looks_capped(seg.frame_ms))) {
        seg.measuring = true;
        seg.warmup_ms = seg.elapsed_ms;
        if (seg.elapsed_ms >= asked_ms + 100) {
            diag::log("bench: warm-up %.1f s longer, the game was still held at 60 FPS",
                      (seg.elapsed_ms - asked_ms) / 1000.0);
        }
        seg.fsr_at_measure = fsr::totals();
        seg.generated_at_measure = framegen::generated_total();
        seg.sampler->start_measuring();
        screen_pacing::start();
    }
    if (seg.elapsed_ms >= (seg.command.warmup_s + seg.command.duration_s) * 1000.0 ||
        seg.frame_ms.size() >= kMaxFrames) {
        end_segment();
    }
}

}  // namespace bench::metrics
