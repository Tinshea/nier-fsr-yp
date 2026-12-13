// The hitch sampler on threads of our own: one long frame where the "Present" thread waits for a worker. The report must
// name the function that waits, and the one that works. Normal frames must not be taken for hitches.
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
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

__declspec(noinline) void heavy_work() {
    for (const double end = ms_now() + 30; ms_now() < end;) {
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

}  // namespace

int main() {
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
    CHECK(looks >= 15 && waits * 4 >= looks * 3 && works * 4 >= looks * 3);
    DeleteFileW(path.c_str());
    std::printf("ok\n");
    return 0;
}
