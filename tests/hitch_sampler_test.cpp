// The hitch sampler on threads of our own: one long frame where the "Present" thread waits for a worker. The report must
// name the function that waits, and the one that works. Normal frames must not be taken for hitches.
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <thread>

#include "bench/hitch_sampler.h"

#define CHECK(condition)                                     \
    if (!(condition)) {                                      \
        std::printf("line %d: %s\n", __LINE__, #condition); \
        return 1;                                            \
    }

namespace {

HANDLE g_work, g_done;
volatile unsigned g_sink = 0;

double ms_now() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

double g_work_ms = 30;

__declspec(noinline) void heavy_work() {
    for (const double end = ms_now() + g_work_ms; ms_now() < end;) {
        for (unsigned i = 0; i < 2000; ++i) g_sink = g_sink + i;
    }
}

__declspec(noinline) void wait_for_worker() {
    SetEvent(g_work);
    WaitForSingleObject(g_done, INFINITE);
    g_sink = g_sink + 1;  // no tail call
}

// Is one of the addresses "module+0x..." of `line` inside `function`?
bool names(const std::string& line, void (*function)()) {
    DWORD64 base = 0;
    const PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(function), &base, nullptr);
    if (!entry) return false;
    for (size_t at = line.find("hitch_sampler_test.exe+0x"); at != std::string::npos;
         at = line.find("hitch_sampler_test.exe+0x", at + 1)) {
        const unsigned long long offset = std::stoull(line.substr(at + 25), nullptr, 16);
        if (offset >= entry->BeginAddress && offset < entry->EndAddress) return true;
    }
    return false;
}

// NAMS ends the game at the first access violation, even a caught one: the sampler must cause none.
unsigned g_violations = 0;
LONG CALLBACK count_violations(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) ++g_violations;
    return EXCEPTION_CONTINUE_SEARCH;
}

// Lanes: frames where the Present thread waits 8 ms for the worker, then works 4 ms itself.
int lanes(const std::wstring& path, const wchar_t* keep) {
    SetThreadDescription(GetCurrentThread(), L"main thread");
    g_work_ms = 8;
    bench::hitch_sampler::start(path, true);
    bench::hitch_sampler::after_present(false);
    Sleep(300);
    for (int i = 0; i < 200; ++i) {
        wait_for_worker();
        for (const double end = ms_now() + 4; ms_now() < end;) g_sink = g_sink + 1;
        bench::hitch_sampler::after_present(true);
    }
    bench::hitch_sampler::after_present(false);
    Sleep(500);

    std::ifstream file(path);
    unsigned segments = 0, looks = 0, named = 0;
    std::map<std::string, std::string> chains;
    std::string present;
    unsigned waiting = 0, waited_for = 0;
    for (std::string line; std::getline(file, line);) {
        std::istringstream words(line);
        std::string kind, first;
        words >> kind >> first;
        segments += kind == "segment";
        if (kind == "T" && line.find("(present) main thread") != std::string::npos) {
            present = first + ":";
            ++named;
        }
        if (kind == "C") chains[first] = line;
        if (kind != "L") continue;
        ++looks;
        bool waits = false, works = false;
        std::string item;
        words >> item;  // time since Present
        while (words >> item) {
            const size_t last = item.rfind(':');
            if (item.find(':') == last) continue;  // no chain
            const std::string& chain = chains[item.substr(last + 1)];
            if (item.rfind(present, 0) == 0) {
                waits = names(chain, &wait_for_worker);
            } else {
                works = works || names(chain, &heavy_work);
            }
        }
        waiting += waits;
        waited_for += waits && works;
    }
    file.close();
    std::printf("looks %u, waiting %u, of which the worker works %u, violations %u\n", looks, waiting, waited_for, g_violations);
    CHECK(segments == 1 && named == 1 && looks >= 800);
    CHECK(waiting * 2 >= looks && waiting * 10 <= looks * 9 && waited_for * 10 >= waiting * 9);
    CHECK(g_violations == 0);
    if (keep) CopyFileW(path.c_str(), keep, FALSE);
    DeleteFileW(path.c_str());
    std::printf("ok\n");
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    AddVectoredExceptionHandler(1, &count_violations);
    wchar_t folder[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, folder) != 0);
    const std::wstring path = std::wstring(folder) + L"nier_fsr_hitches_" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    DeleteFileW(path.c_str());
    g_work = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread([] {
        for (;;) {
            WaitForSingleObject(g_work, INFINITE);
            heavy_work();
            SetEvent(g_done);
        }
    }).detach();
    timeBeginPeriod(1);
    if (argc > 1 && std::wstring(argv[1]) == L"lanes") return lanes(path, argc > 2 ? argv[2] : nullptr);
    bench::hitch_sampler::start(path);
    bench::hitch_sampler::after_present(false);
    Sleep(300);
    for (int i = 0; i < 900; ++i) {
        if (i == 600) {
            wait_for_worker();
        } else {
            Sleep(5);
        }
        bench::hitch_sampler::after_present(true);
    }
    bench::hitch_sampler::after_present(false);
    Sleep(300);

    std::ifstream file(path);
    unsigned hitches = 0, normals = 0, looks = 0, waits = 0, works = 0;
    bool ours = false;
    for (std::string line; std::getline(file, line);) {
        if (line.rfind("hitch ", 0) == 0) {
            ours = std::stod(line.substr(20)) >= 28;  // another program can hold a frame back too
            hitches += ours;
        } else if (line.rfind("normal ", 0) == 0) {
            ours = false;
            ++normals;
        } else if (ours) {
            looks += line.rfind("  +", 0) == 0;
            waits += line.find("(present)") != std::string::npos && names(line, &wait_for_worker);
            works += line.find("(present)") == std::string::npos && names(line, &heavy_work);
        }
    }
    file.close();
    std::printf("hitches %u, normal frames %u, looks %u, waiting %u, working %u\n", hitches, normals, looks, waits, works);
    CHECK(hitches >= 1 && normals >= 1);
    CHECK(g_violations == 0);
    CHECK(looks >= 15 && waits * 4 >= looks * 3 && works * 4 >= looks * 3);
    DeleteFileW(path.c_str());
    std::printf("ok\n");
    return 0;
}
