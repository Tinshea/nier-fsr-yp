#include "diag/log.h"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <deque>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace diag {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;

// Les lignes sont écrites par un thread à part : une écriture sur le disque peut bloquer des centaines de
// millisecondes (b4_s49 : 278 ms dans fflush, sur le thread de Present, donc une image gelée). log() ne fait que
// formater et mettre la ligne en file.
std::mutex g_queue_mutex;
std::condition_variable g_queue_ready;
std::deque<std::string> g_queue;
unsigned long long g_dropped = 0;
constexpr size_t kMaxQueued = 20000;

void writer() {
    for (;;) {
        std::deque<std::string> lines;
        unsigned long long dropped = 0;
        {
            std::unique_lock lock(g_queue_mutex);
            g_queue_ready.wait(lock, [] { return !g_queue.empty(); });
            lines.swap(g_queue);
            dropped = g_dropped;
            g_dropped = 0;
        }
        const std::lock_guard lock(g_mutex);
        if (g_file == nullptr) {
            continue;
        }
        if (dropped) {
            std::fprintf(g_file, "(%llu lignes du journal perdues : file pleine)\r\n", dropped);
        }
        for (const std::string& line : lines) {
            std::fwrite(line.data(), 1, line.size(), g_file);
        }
        std::fflush(g_file);
    }
}

// Chemin de notre DLL, pas du processus (qui est NAMS.exe).
std::wstring module_directory() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&module_directory), &self)) {
        return {};
    }
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        return {};
    }
    path.resize(length);
    return path.substr(0, path.find_last_of(L"\\/") + 1);
}

}  // namespace

std::wstring directory() { return module_directory(); }

bool Flag::read() {
    if (calls_++ % 60 == 0) {
        const bool found = GetFileAttributesW((module_directory() + name_).c_str()) != INVALID_FILE_ATTRIBUTES;
        if (found != on_) {
            on_ = found;
            log("diagnostic : %ls %s", name_, found ? "présent" : "retiré");
        }
    }
    return on_;
}

void open_log() {
    const std::lock_guard lock(g_mutex);
    if (g_file != nullptr) {
        return;
    }
    const std::wstring folder = module_directory();
    if (!folder.empty()) {
        // Le journal de la session précédente est gardé : un gel ou un plantage se lit après le relancement.
        MoveFileExW((folder + L"nier_fsr.log").c_str(), (folder + L"nier_fsr.previous.log").c_str(),
                    MOVEFILE_REPLACE_EXISTING);
        g_file = _wfsopen((folder + L"nier_fsr.log").c_str(), L"wb", _SH_DENYWR);
        if (g_file != nullptr) {
            std::thread(writer).detach();
        }
    }
}

void log(const char* format, ...) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    char head[32];
    std::snprintf(head, sizeof(head), "%04u-%02u-%02u %02u:%02u:%02u.%03u ", now.wYear, now.wMonth, now.wDay,
                  now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    std::string line = head;
    va_list args;
    va_start(args, format);
    va_list copy;
    va_copy(copy, args);
    const int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (length > 0) {
        const size_t at = line.size();
        line.resize(at + static_cast<size_t>(length) + 1);
        std::vsnprintf(line.data() + at, static_cast<size_t>(length) + 1, format, args);
        line.resize(at + static_cast<size_t>(length));
    }
    va_end(args);
    line += "\r\n";
    {
        const std::lock_guard lock(g_queue_mutex);
        if (g_queue.size() >= kMaxQueued) {
            ++g_dropped;
            return;
        }
        g_queue.push_back(std::move(line));
    }
    g_queue_ready.notify_one();
}

namespace watch {
namespace {

struct Event {
    std::atomic<unsigned long long> time{0};
    std::atomic<unsigned long long> detail{0};
    std::atomic<const char*> what{nullptr};
    std::atomic<unsigned> thread{0};
    std::atomic<char> kind{' '};  // '>' entrée, '<' sortie
};

constexpr unsigned kEvents = 128;
constexpr unsigned kSlots = 32;
Event g_events[kEvents];
std::atomic<unsigned> g_next{0};

struct Slot {
    std::atomic<unsigned> thread{0};
    std::atomic<const char*> what{nullptr};   // phase la plus récente du thread
    std::atomic<unsigned long long> since{0};
    std::atomic<unsigned long long> detail{0};
    std::atomic<int> depth{0};
    std::atomic<unsigned long long> reported{0};
};
Slot g_slots[kSlots];
std::atomic<bool> g_started{false};

Slot& slot_for(unsigned thread) {
    for (unsigned i = 0; i < kSlots; ++i) {
        unsigned expected = 0;
        if (g_slots[i].thread.load() == thread || g_slots[i].thread.compare_exchange_strong(expected, thread)) {
            return g_slots[i];
        }
    }
    return g_slots[thread % kSlots];
}

void record(char kind, const char* what, unsigned long long detail, unsigned thread) {
    Event& event = g_events[g_next.fetch_add(1) % kEvents];
    event.kind = kind;
    event.what = what;
    event.detail = detail;
    event.thread = thread;
    event.time = GetTickCount64();
}

// Pile exacte d'un thread (dépilage par les tables de la plateforme), sans symboles : module + décalage.
void dump_stack(unsigned thread_id, unsigned depth_max) {
    const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, thread_id);
    if (!thread) {
        return;
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    bool ok = false;
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
        ok = GetThreadContext(thread, &context) != FALSE;
        if (!ok) {
            ResumeThread(thread);
        }
    }
    if (ok) {
        char line[1400];
        int length = std::snprintf(line, sizeof(line), "pile du thread %u :", thread_id);
        for (unsigned depth = 0; depth < depth_max && context.Rip != 0 && length < 1200; ++depth) {
            const DWORD64 pc = context.Rip;
            DWORD64 base = 0;
            char module[MAX_PATH] = {};
            if (void* header = RtlPcToFileHeader(reinterpret_cast<void*>(pc), reinterpret_cast<void**>(&base))) {
                GetModuleFileNameA(static_cast<HMODULE>(header), module, MAX_PATH);
            }
            const char* name = std::strrchr(module, 0x5C);  // barre oblique inverse
            length += std::snprintf(line + length, sizeof(line) - length, " %s+0x%llx", name ? name + 1 : "?",
                                    static_cast<unsigned long long>(pc - base));
            const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(pc, &base, nullptr);
            if (entry) {
                void* handler_data = nullptr;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, const_cast<RUNTIME_FUNCTION*>(entry), &context,
                                 &handler_data, &frame, nullptr);
            } else {
                context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                context.Rsp += 8;
            }
        }
        ResumeThread(thread);
        log("chien de garde : %s", line);
    }
    CloseHandle(thread);
}

void dump_all_stacks(unsigned stuck_thread) {
    dump_stack(stuck_thread, 40);
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return;
    }
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != stuck_thread &&
            entry.th32ThreadID != GetCurrentThreadId()) {
            dump_stack(entry.th32ThreadID, 18);
        }
    }
    CloseHandle(snapshot);
}

void dog() {
    for (;;) {
        Sleep(500);
        const unsigned long long now = GetTickCount64();
        bool dumped = false;
        for (Slot& slot : g_slots) {
            const char* what = slot.what.load();
            const unsigned long long since = slot.since.load();
            if (!what || slot.depth.load() <= 0 || now - since < 2000 || slot.reported.load() == since) {
                continue;
            }
            slot.reported = since;
            log("chien de garde : thread %u dans « %s » (détail %llu) depuis %llu ms", slot.thread.load(), what,
                slot.detail.load(), now - since);
            dumped = true;
            dump_all_stacks(slot.thread.load());
        }
        if (dumped) {
            const unsigned end = g_next.load();
            for (unsigned i = end > 40 ? end - 40 : 0; i < end; ++i) {
                const Event& event = g_events[i % kEvents];
                if (event.what.load()) {
                    log("chien de garde :   il y a %llu ms, thread %u %c %s (%llu)", now - event.time.load(),
                        event.thread.load(), event.kind.load(), event.what.load(), event.detail.load());
                }
            }
        }
    }
}

}  // namespace

Scope::Scope(const char* what, unsigned long long detail) : what_(what), detail_(detail) {
    if (!g_started.exchange(true)) {
        std::thread(dog).detach();
    }
    const unsigned thread = GetCurrentThreadId();
    Slot& slot = slot_for(thread);
    slot.depth.fetch_add(1);
    slot.detail = detail;
    slot.what = what;
    slot.since = GetTickCount64();
    record('>', what, detail, thread);
}

Scope::~Scope() {
    const unsigned thread = GetCurrentThreadId();
    Slot& slot = slot_for(thread);
    record('<', what_, detail_, thread);
    if (slot.depth.fetch_sub(1) <= 1) {
        slot.what = nullptr;
    } else {
        slot.since = GetTickCount64();  // retour dans l'appel englobant
    }
}

}  // namespace watch

}  // namespace diag
