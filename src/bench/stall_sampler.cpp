#include "bench/stall_sampler.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "bench/metrics.h"
#include "capture/pipeline_clock.h"
#include "capture/resource_clock.h"

namespace bench::stall_sampler {
namespace {

constexpr double kStallStartMs = 30;  // no Present for this long: start sampling
constexpr double kStallLogMs = 40;    // frames at least this long are written
constexpr double kSampleEveryMs = 5;
constexpr unsigned kBusyThreads = 3;      // sampled besides the Present thread
constexpr unsigned kStackCandidates = 24;  // module addresses kept per sample
constexpr size_t kStackBytes = 16 * 1024;
constexpr unsigned kMaxSamplesPerStall = 200;

std::atomic<LONGLONG> g_last_present{0};
std::atomic<DWORD> g_present_thread{0};
std::atomic<bool> g_started{false};
double g_qpc_per_ms = 0;

struct Module {
    uintptr_t base = 0, end = 0;
    char name[48] = {};
};
std::vector<Module> g_modules;

struct Watched {
    DWORD id = 0;
    HANDLE handle = nullptr;
    ULONGLONG cpu = 0;  // 100 ns units, at the previous sample
};

alignas(16) unsigned char g_stack[kStackBytes];

ULONGLONG thread_cpu(HANDLE thread) {
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) return 0;
    const auto value = [](const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return value(kernel) + value(user);
}

void load_modules() {
    g_modules.clear();
    HMODULE handles[1024];
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), handles, sizeof(handles), &needed)) return;
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), 1024);
    for (DWORD i = 0; i < count; ++i) {
        MODULEINFO info{};
        if (!K32GetModuleInformation(GetCurrentProcess(), handles[i], &info, sizeof(info))) continue;
        Module m;
        m.base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        m.end = m.base + info.SizeOfImage;
        char path[MAX_PATH] = {};
        K32GetModuleBaseNameA(GetCurrentProcess(), handles[i], path, sizeof(path));
        std::snprintf(m.name, sizeof(m.name), "%s", path);
        g_modules.push_back(m);
    }
    std::sort(g_modules.begin(), g_modules.end(), [](const Module& a, const Module& b) { return a.base < b.base; });
}

const Module* module_of(uintptr_t address) {
    auto it = std::upper_bound(g_modules.begin(), g_modules.end(), address,
                               [](uintptr_t a, const Module& m) { return a < m.base; });
    if (it == g_modules.begin()) return nullptr;
    --it;
    return address < it->end ? &*it : nullptr;
}

std::string where(uintptr_t address) {
    char text[96];
    const Module* m = module_of(address);
    if (m) {
        std::snprintf(text, sizeof(text), "%s+0x%llx", m->name, static_cast<unsigned long long>(address - m->base));
    } else {
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(address));
    }
    return text;
}

// Copies the top of a (suspended) thread's stack. No C++ objects here: structured exception handling.
size_t copy_stack(uintptr_t rsp) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<void*>(rsp), &info, sizeof(info))) return 0;
    const uintptr_t region_end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    size_t size = region_end > rsp ? region_end - rsp : 0;
    size = size > kStackBytes ? kStackBytes : size;
    __try {
        std::memcpy(g_stack, reinterpret_cast<const void*>(rsp), size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return size;
}

// Suspends the thread, copies its registers and stack top, resumes it. Nothing allocated while it is suspended.
bool sample(HANDLE thread, CONTEXT& context, size_t& stack_size) {
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) return false;
    context = {};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const bool ok = GetThreadContext(thread, &context) != 0;
    stack_size = ok ? copy_stack(context.Rsp) : 0;
    ResumeThread(thread);
    return ok;
}

struct Stall {
    LONGLONG present_before = 0;  // Present that started the stall
    uint64_t resources = 0, resource_ticks = 0, pipelines = 0, pipeline_ticks = 0;
    ULONGLONG io_read = 0;
    std::vector<Watched> threads;
    std::string samples;
    unsigned sample_count = 0;
    LONGLONG last_sample = 0;
};

ULONGLONG io_read_bytes() {
    IO_COUNTERS io{};
    return GetProcessIoCounters(GetCurrentProcess(), &io) ? io.ReadTransferCount : 0;
}

void begin(Stall& s, LONGLONG present) {
    s = Stall{};
    s.present_before = present;
    s.resources = capture::resource_clock::created.load();
    s.resource_ticks = capture::resource_clock::ticks.load();
    s.pipelines = capture::pipeline_clock::created.load();
    s.pipeline_ticks = capture::pipeline_clock::ticks.load();
    s.io_read = io_read_bytes();
    load_modules();
    const DWORD self = GetCurrentThreadId();
    const DWORD process = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                              entry.th32ThreadID);
        if (!h) continue;
        s.threads.push_back({entry.th32ThreadID, h, thread_cpu(h)});
    }
    CloseHandle(snapshot);
}

void take_samples(Stall& s, LONGLONG now) {
    if (s.sample_count >= kMaxSamplesPerStall) return;
    struct Busy {
        Watched* thread;
        ULONGLONG delta;
    };
    std::vector<Busy> busy;
    const DWORD present_thread = g_present_thread.load();
    for (Watched& t : s.threads) {
        const ULONGLONG cpu = thread_cpu(t.handle);
        busy.push_back({&t, cpu - t.cpu});
        t.cpu = cpu;
    }
    std::sort(busy.begin(), busy.end(), [](const Busy& a, const Busy& b) { return a.delta > b.delta; });
    std::vector<Busy> chosen;
    for (const Busy& b : busy) {
        if (b.thread->id == present_thread) chosen.insert(chosen.begin(), b);
    }
    for (const Busy& b : busy) {
        if (chosen.size() >= kBusyThreads + 1) break;
        if (b.thread->id != present_thread && b.delta > 0) chosen.push_back(b);
    }
    const double at = static_cast<double>(now - s.present_before) / g_qpc_per_ms;
    for (const Busy& b : chosen) {
        CONTEXT context;
        size_t stack_size = 0;
        if (!sample(b.thread->handle, context, stack_size)) continue;
        char head[160];
        std::snprintf(head, sizeof(head), "  +%6.1f ms  thread %5lu%s  cpu %5.1f ms  rip %s |", at,
                      static_cast<unsigned long>(b.thread->id), b.thread->id == present_thread ? " (present)" : "",
                      static_cast<double>(b.delta) / 10000.0, where(context.Rip).c_str());
        std::string line = head;
        unsigned found = 0;
        for (size_t off = 0; off + sizeof(uintptr_t) <= stack_size && found < kStackCandidates;
             off += sizeof(uintptr_t)) {
            uintptr_t value;
            std::memcpy(&value, g_stack + off, sizeof(value));
            if (module_of(value)) {
                line += " " + where(value);
                ++found;
            }
        }
        s.samples += line + "\n";
        ++s.sample_count;
    }
    s.last_sample = now;
}

void finish(Stall& s, LONGLONG present_after) {
    const double ms = static_cast<double>(present_after - s.present_before) / g_qpc_per_ms;
    if (ms >= kStallLogMs && s.sample_count > 0) {
        const double qpc_per_ms = g_qpc_per_ms;
        const uint64_t resources = capture::resource_clock::created.load() - s.resources;
        const double resource_ms =
            static_cast<double>(capture::resource_clock::ticks.load() - s.resource_ticks) / qpc_per_ms;
        const uint64_t pipelines = capture::pipeline_clock::created.load() - s.pipelines;
        const double pipeline_ms =
            static_cast<double>(capture::pipeline_clock::ticks.load() - s.pipeline_ticks) / qpc_per_ms;
        const double read_mb = static_cast<double>(io_read_bytes() - s.io_read) / (1024.0 * 1024.0);
        SYSTEMTIME t;
        GetLocalTime(&t);
        char head[320];
        std::snprintf(head, sizeof(head),
                      "stall %02u:%02u:%02u.%03u  %.1f ms  resources %llu (%.1f ms)  pipelines %llu (%.1f ms)  "
                      "read %.1f MB  threads %zu\n",
                      t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, ms, static_cast<unsigned long long>(resources),
                      resource_ms, static_cast<unsigned long long>(pipelines), pipeline_ms, read_mb, s.threads.size());
        FILE* file = nullptr;
        if (_wfopen_s(&file, (metrics::directory() + L"stalls.txt").c_str(), L"ab") == 0 && file) {
            std::fputs(head, file);
            std::fputs(s.samples.c_str(), file);
            std::fclose(file);
        }
    }
    for (Watched& t : s.threads) CloseHandle(t.handle);
    s.threads.clear();
}

void run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    Stall stall;
    bool in_stall = false;
    for (;;) {
        Sleep(1);
        const LONGLONG last = g_last_present.load();
        if (in_stall && last != stall.present_before) {
            finish(stall, last);
            in_stall = false;
        }
        if (!metrics::segment_running() || last == 0) continue;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double gap = static_cast<double>(now.QuadPart - last) / g_qpc_per_ms;
        if (gap < kStallStartMs) continue;
        if (!in_stall) {
            begin(stall, last);
            in_stall = true;
        }
        if (static_cast<double>(now.QuadPart - stall.last_sample) / g_qpc_per_ms >= kSampleEveryMs) {
            take_samples(stall, now.QuadPart);
        }
    }
}

}  // namespace

void after_present() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_present_thread = GetCurrentThreadId();
    g_last_present = now.QuadPart;
    if (!g_started.exchange(true)) {
        // Research tool only: it costs frames (b4_s34: over the sea went from 0 to 52 stutters a minute with it).
        if (GetFileAttributesW((metrics::directory() + L"stalls.flag").c_str()) == INVALID_FILE_ATTRIBUTES) {
            return;
        }
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        g_qpc_per_ms = static_cast<double>(frequency.QuadPart) / 1000.0;
        std::thread(run).detach();
    }
}

}  // namespace bench::stall_sampler
