#include "bench/hitch_sampler.h"

#include <windows.h>
#include <intrin.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace bench::hitch_sampler {
namespace {

constexpr double kHitchMs = 18;        // frames at least this long are written
constexpr double kNormalMs = 13;       // frames under this feed the usual figures, and can be written to compare
constexpr double kNormalEveryMs = 3000;
constexpr double kRefreshMs = 500;     // list of threads
constexpr size_t kLooks = 128;
constexpr size_t kThreads = 512;       // one slot for each thread seen, never reused
constexpr size_t kBusy = 2;            // looked at besides the Present thread
constexpr size_t kChain = 24;
constexpr size_t kStackBytes = 32 * 1024;

std::atomic<LONGLONG> g_last_present{0};
std::atomic<DWORD> g_present_thread{0};
std::atomic<bool> g_measuring{false};
std::atomic<bool> g_started{false};

struct Slot {
    DWORD id = 0;
    HANDLE handle = nullptr;
    ULONG64 cycles = 0;
    double usual_ms = 0;  // processor time in a normal frame, sliding average
    bool seen = false;
};
struct Chain {
    size_t slot = kThreads;  // kThreads: empty
    std::array<uintptr_t, kChain> at{};
};
struct Look {
    LONGLONG time = 0;
    ULONGLONG read = 0;  // bytes read by the process since it started
    std::array<float, kThreads> ms{};  // processor time of each thread since the previous look
    std::array<Chain, kBusy + 1> chains{};
};
struct Module {
    uintptr_t base = 0, end = 0;
    char name[48] = {};
};

alignas(16) unsigned char g_stack[kStackBytes];

// Copies the top of a (suspended) thread's stack. Never under __try: NAMS takes a caught fault for a crash and ends the game.
size_t copy_stack(uintptr_t rsp) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<void*>(rsp), &info, sizeof(info))) return 0;
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    size_t size = end > rsp ? end - rsp : 0;
    size = size > kStackBytes ? kStackBytes : size;
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(rsp), g_stack, size, &copied) ? copied : 0;
}

// One step up the call chain, on the copy. No C++ objects here either.
bool step(CONTEXT& context, uintptr_t copy_end) {
    __try {
        DWORD64 base = 0;
        if (PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
            void* data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &data, &frame, nullptr);
        } else {
            if (context.Rsp + 8 > copy_end) return false;
            context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
            context.Rsp += 8;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

class Sampler {
public:
    explicit Sampler(std::wstring path) : path_(std::move(path)) {}

    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        qpc_per_ms_ = static_cast<double>(frequency.QuadPart) / 1000.0;
        const LONGLONG t0 = now();
        const ULONG64 c0 = __rdtsc();
        Sleep(100);
        cycles_per_ms_ = static_cast<double>(__rdtsc() - c0) / (static_cast<double>(now() - t0) / qpc_per_ms_);
        // Sleep(1) can last 15 ms, depending on what the game asked of Windows.
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        for (;;) {
            LARGE_INTEGER due;
            due.QuadPart = -10000;
            if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) ||
                WaitForSingleObject(timer, 100) != WAIT_OBJECT_0) {
                Sleep(1);
            }
            tick();
        }
    }

private:
    static LONGLONG now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    double ms(LONGLONG from, LONGLONG to) const { return static_cast<double>(to - from) / qpc_per_ms_; }

    void tick() {
        if (!g_measuring.load()) {
            frame_start_ = 0;
            ready_ = false;
            flush();
            return;
        }
        if (!ready_) {  // a segment starts: everything slow is done now, not during a hitch
            load_modules();
            refresh_threads();
            last_refresh_ = last_normal_ = last_hitch_ = now();
            next_ = count_ = 0;
            ready_ = true;
        }
        const LONGLONG present = g_last_present.load();
        look();
        if (present != frame_start_) {
            if (frame_start_ != 0) frame(frame_start_, present);
            frame_start_ = present;
        }
        const LONGLONG t = now();
        if (ms(last_refresh_, t) >= kRefreshMs && ms(present, t) < 3) {
            refresh_threads();
            last_refresh_ = t;
        }
        if (ms(last_hitch_, t) >= 500) flush();  // hitches come in groups: no file access in between
    }

    void look() {
        Look& out = looks_[next_];
        next_ = (next_ + 1) % kLooks;
        count_ = (std::min)(count_ + 1, kLooks);
        out.ms.fill(0);
        for (Chain& c : out.chains) c.slot = kThreads;
        out.time = now();
        IO_COUNTERS io{};
        out.read = GetProcessIoCounters(GetCurrentProcess(), &io) ? io.ReadTransferCount : 0;
        const DWORD present = g_present_thread.load();
        size_t chosen[kBusy + 1];
        std::fill(std::begin(chosen), std::end(chosen), kThreads);
        for (size_t i = 0; i < slots_.size(); ++i) {
            Slot& s = slots_[i];
            if (!s.handle) continue;
            ULONG64 cycles = 0;
            if (!QueryThreadCycleTime(s.handle, &cycles)) continue;
            out.ms[i] = static_cast<float>(static_cast<double>(cycles - s.cycles) / cycles_per_ms_);
            s.cycles = cycles;
            if (s.id == present) {
                chosen[0] = i;
                continue;
            }
            size_t candidate = i;
            for (size_t k = 1; k <= kBusy && candidate != kThreads; ++k) {
                if (out.ms[candidate] > 0.05f && (chosen[k] == kThreads || out.ms[candidate] > out.ms[chosen[k]])) {
                    std::swap(candidate, chosen[k]);
                }
            }
        }
        for (size_t k = 0; k <= kBusy; ++k) {
            if (chosen[k] != kThreads) chain_of(chosen[k], out.chains[k]);
        }
    }

    // Suspends the thread, copies its registers and the top of its stack, resumes it; nothing is allocated and no lock is
    // taken meanwhile. The chain is found afterwards.
    void chain_of(size_t slot, Chain& out) {
        const HANDLE thread = slots_[slot].handle;
        if (SuspendThread(thread) == static_cast<DWORD>(-1)) return;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        const bool ok = GetThreadContext(thread, &context) != 0;
        const uintptr_t real = context.Rsp;
        const size_t size = ok ? copy_stack(real) : 0;
        ResumeThread(thread);
        if (size == 0) return;
        out.slot = slot;
        out.at.fill(0);
        const uintptr_t copy = reinterpret_cast<uintptr_t>(g_stack);
        // Registers that point into the stack must point into the copy, before every step.
        const auto move = [&] {
            for (DWORD64* r : {&context.Rsp, &context.Rbp, &context.Rbx, &context.Rsi, &context.Rdi, &context.R12,
                               &context.R13, &context.R14, &context.R15}) {
                if (*r >= real && *r < real + size) *r = copy + (*r - real);
            }
        };
        move();
        for (size_t i = 0; i < kChain && context.Rip != 0; ++i) {
            out.at[i] = context.Rip;
            if (context.Rsp < copy || context.Rsp + 8 > copy + size || !step(context, copy + size)) break;
            move();
        }
    }

    // A frame has ended. The looks between its two Presents are still in memory.
    void frame(LONGLONG from, LONGLONG to) {
        const double length = ms(from, to);
        std::vector<const Look*> in;
        ULONGLONG read_before = 0;
        for (size_t i = 0; i < count_; ++i) {
            const Look& l = looks_[(next_ + kLooks - count_ + i) % kLooks];
            if (l.time <= from) read_before = l.read;
            if (l.time > from && l.time <= to) in.push_back(&l);
        }
        if (in.empty()) return;
        std::vector<std::pair<double, size_t>> use;
        for (size_t i = 0; i < slots_.size(); ++i) {
            double sum = 0;
            for (const Look* l : in) sum += l->ms[i];
            if (length < kNormalMs) slots_[i].usual_ms += (sum - slots_[i].usual_ms) * 0.05;
            use.push_back({sum, i});
        }
        const bool hitch = length >= kHitchMs;
        if (hitch) last_hitch_ = to;
        if (!hitch && (length >= kNormalMs || ms(last_normal_, to) < kNormalEveryMs)) return;
        if (!hitch) last_normal_ = to;

        std::sort(use.rbegin(), use.rend());
        SYSTEMTIME t;
        GetLocalTime(&t);
        char line[256];
        std::snprintf(line, sizeof(line), "%s %02u:%02u:%02u.%03u  %.1f ms  looks %zu  read %.1f MB\n",
                      hitch ? "hitch" : "normal", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, length, in.size(),
                      read_before ? static_cast<double>(in.back()->read - read_before) / 1048576.0 : 0.0);
        text_ += line;
        for (size_t i = 0; i < use.size() && i < 8 && use[i].first >= 0.3; ++i) {
            const Slot& s = slots_[use[i].second];
            std::snprintf(line, sizeof(line), "  thread %5lu%s  cpu %5.1f ms (usual %.1f)\n", static_cast<unsigned long>(s.id),
                          s.id == g_present_thread.load() ? " (present)" : "", use[i].first, s.usual_ms);
            text_ += line;
        }
        ULONGLONG read = read_before;
        for (const Look* l : in) {
            std::snprintf(line, sizeof(line), "  +%5.1f ms  read %.1f MB\n", ms(from, l->time),
                          read ? static_cast<double>(l->read - read) / 1048576.0 : 0.0);
            text_ += line;
            read = l->read;
            for (const Chain& c : l->chains) {
                if (c.slot == kThreads) continue;
                const Slot& s = slots_[c.slot];
                std::snprintf(line, sizeof(line), "    %5lu%s %.2f ms |", static_cast<unsigned long>(s.id),
                              s.id == g_present_thread.load() ? " (present)" : "", l->ms[c.slot]);
                text_ += line;
                for (const uintptr_t at : c.at) {
                    if (at == 0) break;
                    text_ += ' ';
                    text_ += where(at);
                }
                text_ += '\n';
            }
        }
    }

    std::string where(uintptr_t address) const {
        char text[96];
        for (const Module& m : modules_) {
            if (address < m.base || address >= m.end) continue;
            std::snprintf(text, sizeof(text), "%s+0x%llx", m.name, static_cast<unsigned long long>(address - m.base));
            return text;
        }
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(address));
        return text;
    }

    void load_modules() {
        modules_.clear();
        std::vector<HMODULE> handles(1024);
        DWORD needed = 0;
        const HANDLE process = GetCurrentProcess();
        if (!K32EnumProcessModules(process, handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed)) {
            return;
        }
        handles.resize((std::min)(handles.size(), static_cast<size_t>(needed) / sizeof(HMODULE)));
        for (const HMODULE handle : handles) {
            MODULEINFO info{};
            if (!K32GetModuleInformation(process, handle, &info, sizeof(info))) continue;
            Module m;
            m.base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
            m.end = m.base + info.SizeOfImage;
            char name[MAX_PATH] = {};
            K32GetModuleBaseNameA(process, handle, name, sizeof(name));
            std::snprintf(m.name, sizeof(m.name), "%s", name);
            modules_.push_back(m);
        }
    }

    // The threads of this process only: the documented list (Toolhelp) walks every program of the computer.
    void refresh_threads() {
        using NextThread = LONG(NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
        static const auto next =
            reinterpret_cast<NextThread>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread"));
        if (!next) return;
        for (Slot& s : slots_) s.seen = false;
        constexpr ACCESS_MASK kAccess = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION;
        const DWORD self = GetCurrentThreadId();
        HANDLE previous = nullptr;
        bool keep = true;  // `previous` belongs to a slot (or is nothing): not ours to close
        for (;;) {
            HANDLE thread = nullptr;
            const LONG status = next(GetCurrentProcess(), previous, kAccess, 0, 0, &thread);
            if (!keep) CloseHandle(previous);
            if (status < 0) break;
            previous = thread;
            keep = false;
            const DWORD id = GetThreadId(thread);
            if (id == 0 || id == self) continue;
            const auto known = std::find_if(slots_.begin(), slots_.end(),
                                            [&](const Slot& s) { return s.handle && s.id == id; });
            if (known != slots_.end()) {
                known->seen = true;
                continue;
            }
            if (slots_.size() >= kThreads) continue;
            Slot s;
            s.id = id;
            s.handle = thread;
            s.seen = true;
            QueryThreadCycleTime(thread, &s.cycles);
            slots_.push_back(s);
            keep = true;
        }
        for (Slot& s : slots_) {
            if (!s.seen && s.handle) {
                CloseHandle(s.handle);
                s.handle = nullptr;
            }
        }
    }

    void flush() {
        if (text_.empty()) return;
        FILE* file = nullptr;
        if (_wfopen_s(&file, path_.c_str(), L"ab") == 0 && file) {
            std::fwrite(text_.data(), 1, text_.size(), file);
            std::fclose(file);
        }
        text_.clear();
    }

    std::wstring path_;
    double qpc_per_ms_ = 1, cycles_per_ms_ = 1;
    std::vector<Slot> slots_;
    std::vector<Module> modules_;
    std::array<Look, kLooks> looks_{};
    size_t next_ = 0, count_ = 0;
    bool ready_ = false;
    LONGLONG frame_start_ = 0, last_refresh_ = 0, last_normal_ = 0, last_hitch_ = 0;
    std::string text_;
};

}  // namespace

void start(const std::wstring& path) {
    if (g_started.exchange(true)) return;
    // Never destroyed: the thread uses it until the program ends.
    auto* const sampler = new Sampler(path);
    std::thread([sampler] { sampler->run(); }).detach();
}

void after_present(bool measuring) {
    if (!g_started.load(std::memory_order_relaxed)) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_present_thread = GetCurrentThreadId();
    g_last_present = now.QuadPart;
    g_measuring = measuring;
}

}  // namespace bench::hitch_sampler
