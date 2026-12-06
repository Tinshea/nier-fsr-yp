#include "diag/log.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

namespace diag {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;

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
    }
}

void log(const char* format, ...) {
    const std::lock_guard lock(g_mutex);
    if (g_file == nullptr) {
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    std::fprintf(g_file, "%04u-%02u-%02u %02u:%02u:%02u.%03u ", now.wYear, now.wMonth, now.wDay, now.wHour,
                 now.wMinute, now.wSecond, now.wMilliseconds);
    va_list args;
    va_start(args, format);
    std::vfprintf(g_file, format, args);
    va_end(args);
    std::fputs("\r\n", g_file);
    std::fflush(g_file);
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
