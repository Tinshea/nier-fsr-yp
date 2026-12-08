#include "bench/camera_trace.h"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "diag/log.h"

namespace bench::camera_trace {
namespace {

constexpr unsigned kFrames = 20;
constexpr unsigned kDepth = 8;
constexpr unsigned kStacks = 24;

struct Stack {
    DWORD64 address[kDepth];
    unsigned watch;
    std::atomic<unsigned> count;
};

// Filled by the exception handler: no allocation, no lock there.
Stack g_stacks[kStacks];
std::atomic<unsigned> g_used{0};
std::atomic<bool> g_active{false};
SRWLOCK g_insert = SRWLOCK_INIT;
unsigned g_frames = 0;
PVOID g_handler = nullptr;

void record(const CONTEXT& at, unsigned watch) {
    DWORD64 address[kDepth] = {};
    CONTEXT context = at;
    for (unsigned i = 0; i < kDepth && context.Rip; ++i) {
        address[i] = context.Rip;
        DWORD64 base = 0;
        const auto* function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        if (!function) {  // leaf: the return address is on top of the stack
            context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
            context.Rsp += 8;
            continue;
        }
        void* handler_data = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, const_cast<PRUNTIME_FUNCTION>(function), &context,
                         &handler_data, &establisher, nullptr);
    }
    AcquireSRWLockExclusive(&g_insert);
    const unsigned used = g_used.load();
    unsigned i = 0;
    while (i < used && (g_stacks[i].watch != watch || std::memcmp(g_stacks[i].address, address, sizeof address) != 0)) {
        ++i;
    }
    if (i == used && used < kStacks) {
        std::memcpy(g_stacks[i].address, address, sizeof address);
        g_stacks[i].watch = watch;
        g_stacks[i].count = 0;
        g_used = used + 1;
    }
    if (i < kStacks) {
        ++g_stacks[i].count;
    }
    ReleaseSRWLockExclusive(&g_insert);
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode != static_cast<DWORD>(EXCEPTION_SINGLE_STEP) ||
        (info->ContextRecord->Dr6 & 3) == 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (g_active.load()) {
        record(*info->ContextRecord, (info->ContextRecord->Dr6 & 1) ? 0 : 1);
    }
    info->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Sets (or clears, with null) the two breakpoints on every thread of the process. Runs on its own thread, which is
// the only one left without them.
struct Arm {
    const uint8_t* camera;
    unsigned threads;
};

DWORD WINAPI arm_thread(void* parameter) {
    auto& arm = *static_cast<Arm*>(parameter);
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 1;
    }
    THREADENTRY32 entry{sizeof entry};
    for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) {
            continue;
        }
        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE,
                                         entry.th32ThreadID);
        if (!thread) {
            continue;
        }
        if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(thread, &context)) {
                context.Dr0 = arm.camera ? reinterpret_cast<DWORD64>(arm.camera + 0x10) : 0;
                context.Dr1 = arm.camera ? reinterpret_cast<DWORD64>(arm.camera + 0xf0) : 0;
                context.Dr6 = 0;
                // Two local breakpoints, on writes of four bytes.
                context.Dr7 = arm.camera ? 0x00DD0005 : 0;
                arm.threads += SetThreadContext(thread, &context) ? 1 : 0;
            }
            ResumeThread(thread);
        }
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
    return 0;
}

unsigned arm_all(const uint8_t* camera) {
    Arm arm{camera, 0};
    const HANDLE thread = CreateThread(nullptr, 0, &arm_thread, &arm, 0, nullptr);
    if (!thread) {
        return 0;
    }
    // The arming thread suspends this one while setting its registers.
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return arm.threads;
}

void report() {
    const unsigned used = g_used.load();
    diag::log("bench: camera trace: %u distinct writers", used);
    for (unsigned i = 0; i < used; ++i) {
        char line[600];
        int length = std::snprintf(line, sizeof line, "bench: camera trace: %s written %u times by",
                                   g_stacks[i].watch == 0 ? "view" : "state", g_stacks[i].count.load());
        for (unsigned f = 0; f < kDepth && g_stacks[i].address[f] && length < 520; ++f) {
            HMODULE module = nullptr;
            char name[MAX_PATH] = "?";
            const auto address = reinterpret_cast<const char*>(g_stacks[i].address[f]);
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, address, &module)) {
                GetModuleFileNameA(module, name, MAX_PATH);
            }
            const char* file = std::strrchr(name, '\\');
            length += std::snprintf(line + length, sizeof line - length, " %s+0x%llx", file ? file + 1 : name,
                                    static_cast<unsigned long long>(g_stacks[i].address[f] -
                                                                    reinterpret_cast<DWORD64>(module)));
        }
        diag::log("%s", line);
    }
}

}  // namespace

void start(const uint8_t* camera) {
    if (g_active.load()) {
        return;
    }
    if (!g_handler) {
        g_handler = AddVectoredExceptionHandler(1, &on_exception);
    }
    if (!g_handler) {
        return;
    }
    g_used = 0;
    g_frames = 0;
    g_active = true;
    const unsigned threads = arm_all(camera);
    diag::log("bench: camera trace starts on %u threads", threads);
}

void on_present() {
    if (!g_active.load() || ++g_frames < kFrames) {
        return;
    }
    arm_all(nullptr);
    g_active = false;
    report();
}

}  // namespace bench::camera_trace
