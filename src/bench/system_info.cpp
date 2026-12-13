#include "bench/system_info.h"

// clang-format off
#include <windows.h>
#include <bcrypt.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>

#include <d3dkmthk.h>
// clang-format on

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "diag/log.h"
#include "menu/menu.h"

#pragma comment(lib, "gdi32.lib")

namespace bench::system {
namespace {

std::string read_file(const std::wstring& path, size_t limit = 1 << 20) {
    std::string text;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) {
        return text;
    }
    char buffer[4096];
    size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < limit) {
        text.append(buffer, n);
    }
    std::fclose(file);
    return text;
}

std::wstring module_path(HMODULE module) {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    return n ? std::wstring(path, n) : std::wstring();
}

HMODULE this_module() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&this_module), &module);
    return module;
}

std::string file_version(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) {
        return "";
    }
    std::vector<unsigned char> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) {
        return "";
    }
    char text[64];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    return text;
}

std::string os_version() {
    struct Info {
        ULONG size, major, minor, build, platform;
        WCHAR csd[128];
    } info{sizeof(Info)};
    using Fn = LONG(WINAPI*)(Info*);
    const auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    if (!fn || fn(&info) != 0) {
        return "";
    }
    char text[64];
    std::snprintf(text, sizeof(text), "%lu.%lu.%lu", info.major, info.minor, info.build);
    return text;
}

// "render_scale = 1.0" in lodmod.toml (a top-level line). < 0: not found.
double render_scale(const std::string& toml) {
    size_t pos = 0;
    while (pos < toml.size()) {
        const size_t end = toml.find('\n', pos);
        const std::string line = toml.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? toml.size() : end + 1;
        if (line.rfind("render_scale", 0) == 0) {
            const size_t eq = line.find('=');
            if (eq != std::string::npos) {
                char* stop = nullptr;
                const double v = std::strtod(line.c_str() + eq + 1, &stop);
                if (stop != line.c_str() + eq + 1 && v > 0) {
                    return v;
                }
            }
        }
    }
    return -1;
}

}  // namespace

std::string utf8(const std::wstring& text) {
    if (text.empty()) {
        return "";
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                      nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string sha256_file(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return "";
    }
    std::string result;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
        BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
        std::vector<unsigned char> buffer(1 << 20);
        DWORD read = 0;
        bool ok = true;
        while (ok && ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read) {
            ok = BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), read, 0));
        }
        unsigned char digest[32];
        if (ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
            static const char* hex = "0123456789abcdef";
            for (const unsigned char b : digest) {
                result += hex[b >> 4];
                result += hex[b & 15];
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return result;
}

IDXGIAdapter3* adapter_of(ID3D12Device* device) {
    if (!device) {
        return nullptr;
    }
    IDXGIFactory4* factory = nullptr;
    IDXGIAdapter3* adapter = nullptr;
    if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter));
        factory->Release();
    }
    return adapter;
}

SystemInfo collect(IDXGIAdapter3* adapter, HWND window, unsigned width, unsigned height) {
    SystemInfo info;
    if (adapter) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            info.gpu = utf8(desc.Description);
        }
        // User-mode driver version (the D3D10 interface check returns it for any WDDM driver).
        LARGE_INTEGER umd{};
        if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
            char text[64];
            std::snprintf(text, sizeof(text), "%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart),
                          HIWORD(umd.LowPart), LOWORD(umd.LowPart));
            info.driver = text;
        }
    }
    char display[96];
    unsigned long hz = 0, mw = 0, mh = 0;
    if (window) {
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
            EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
            hz = mode.dmDisplayFrequency;
            mw = mode.dmPelsWidth;
            mh = mode.dmPelsHeight;
        }
    }
    std::snprintf(display, sizeof(display), "%lux%lu@%lu, swap chain %ux%u", mw, mh, hz, width, height);
    info.display = display;
    // Not module_path(nullptr): that would be NAMS.exe (or a test program), not the game.
    if (const HMODULE game = GetModuleHandleW(L"game.bin")) {
        info.game_bin_sha256 = sha256_file(module_path(game));
    }
    info.nier_fsr_sha256 = sha256_file(module_path(this_module()));
    info.nams_version = file_version(module_path(nullptr));
#ifdef NIER_FSR_VERSION
    info.plugin_version = NIER_FSR_VERSION;
#endif
    info.os = os_version();
    wchar_t processor[128] = {};
    DWORD size = sizeof(processor) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, processor, &size) == ERROR_SUCCESS) {
        info.cpu = utf8(processor);
        while (!info.cpu.empty() && info.cpu.back() == ' ') info.cpu.pop_back();
    }
    info.cpu_threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    MEMORYSTATUSEX memory_state{sizeof(memory_state)};
    if (GlobalMemoryStatusEx(&memory_state)) {
        info.ram_gb = static_cast<double>(memory_state.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
    }
    if (adapter) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            info.vram_total_mb = static_cast<double>(desc.DedicatedVideoMemory) / (1024.0 * 1024.0);
        }
    }
    return info;
}

Settings settings() {
    static constexpr const char* kModes[] = {"off", "native", "quality", "balanced", "performance", "ultra"};
    Settings s;
    s.fsr = menu::fsr_enabled();
    s.upscaler = menu::fsr4_enabled() ? "4" : "3.1";
    const int mode = menu::mode();
    s.mode = mode >= 0 && mode < 6 ? kModes[mode] : "off";
    s.sharpness_percent = static_cast<int>(menu::sharpness() * 100.0f + 0.5f);
    s.frame_generation = menu::frame_generation_enabled();
    s.fast_frame_generation = menu::fast_frame_generation_enabled();
    s.lean_meshes = menu::lean_meshes_enabled();
    s.smooth_loading = menu::smooth_loading_enabled();
    s.shadow_once = menu::shadow_once_enabled();
    s.empty_pads = menu::empty_pads_enabled();
    s.jump_control = menu::jump_control_enabled();
    s.even_steps = menu::even_steps_enabled();
    s.skip_repeats = menu::skip_repeats_enabled();
    s.press_memory = menu::press_memory_enabled();
    s.reactive_mask = menu::reactive_mask_wanted();
    s.object_velocity = menu::object_velocity_enabled();
    const std::wstring store = menu::store();
    if (!store.empty()) {
        json::Value file;
        if (json::parse(read_file(store), file) && file.type == json::Value::Type::Object) {
            s.nier_fsr_file = std::move(file);
        }
        // <game>\nams\_internal\nier_fsr.json -> <game>\nams\lodmod.toml
        const size_t internal = store.rfind(L"\\_internal\\");
        if (internal != std::wstring::npos) {
            s.render_scale = render_scale(read_file(store.substr(0, internal) + L"\\lodmod.toml"));
        }
    }
    return s;
}

namespace {

void gpu_sensors(IDXGIAdapter3* adapter, Memory& m) {
    DXGI_ADAPTER_DESC desc{};
    if (!adapter || FAILED(adapter->GetDesc(&desc))) {
        return;
    }
    D3DKMT_OPENADAPTERFROMLUID open{};
    open.AdapterLuid = desc.AdapterLuid;
    if (D3DKMTOpenAdapterFromLuid(&open) != 0) {
        return;
    }
    const auto query = [&](KMTQUERYADAPTERINFOTYPE type, void* data, unsigned size) {
        D3DKMT_QUERYADAPTERINFO info{};
        info.hAdapter = open.hAdapter;
        info.Type = type;
        info.pPrivateDriverData = data;
        info.PrivateDriverDataSize = size;
        return D3DKMTQueryAdapterInfo(&info) == 0;
    };
    D3DKMT_ADAPTER_PERFDATA card{};
    if (query(KMTQAITYPE_ADAPTERPERFDATA, &card, sizeof card)) {
        if (card.Temperature) m.gpu_temp_c = card.Temperature / 10.0;
        if (card.MemoryFrequency) m.gpu_memory_mhz = static_cast<double>(card.MemoryFrequency) / 1e6;
        if (card.Power) m.gpu_power_percent = card.Power / 10.0;
    }
    D3DKMT_NODE_PERFDATA node{};  // node 0: the 3D engine
    if (query(KMTQAITYPE_NODEPERFDATA, &node, sizeof node) && node.Frequency) {
        m.gpu_core_mhz = static_cast<double>(node.Frequency) / 1e6;
    }
    D3DKMT_CLOSEADAPTER close{open.hAdapter};
    D3DKMTCloseAdapter(&close);
}

double cpu_load() {
    static unsigned long long idle_before = 0, busy_before = 0;
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) {
        return -1;
    }
    const auto value = [](const FILETIME& t) {
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    const unsigned long long idle_now = value(idle), total_now = value(kernel) + value(user);  // kernel includes idle
    const unsigned long long idle_delta = idle_now - idle_before, total_delta = total_now - busy_before;
    const bool first = busy_before == 0;
    idle_before = idle_now;
    busy_before = total_now;
    return first || !total_delta ? -1 : 100.0 * static_cast<double>(total_delta - idle_delta) / total_delta;
}

}  // namespace

Memory memory(IDXGIAdapter3* adapter) {
    Memory m;
    gpu_sensors(adapter, m);
    m.cpu_percent = cpu_load();
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
        m.local_mb = static_cast<double>(info.CurrentUsage) / (1024.0 * 1024.0);
    }
    if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &info))) {
        m.nonlocal_mb = static_cast<double>(info.CurrentUsage) / (1024.0 * 1024.0);
    }
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters))) {
        m.private_mb = static_cast<double>(counters.PrivateUsage) / (1024.0 * 1024.0);
    }
    static unsigned long long read_before = 0;
    IO_COUNTERS io{};
    if (GetProcessIoCounters(GetCurrentProcess(), &io)) {
        if (read_before) {
            m.io_read_mb = static_cast<double>(io.ReadTransferCount - read_before) / (1024.0 * 1024.0);
        }
        read_before = io.ReadTransferCount;
    }
    return m;
}

std::vector<ThreadTime> thread_times() {
    std::vector<ThreadTime> out;
    using DescriptionFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const auto describe =
        reinterpret_cast<DescriptionFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return out;
    }
    const DWORD pid = GetCurrentProcessId();
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != pid) {
            continue;
        }
        HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
        if (!thread) {
            continue;
        }
        FILETIME created, exited, kernel, user;
        if (GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
            ThreadTime t{entry.th32ThreadID, "", 0};
            t.cpu = (static_cast<unsigned long long>(kernel.dwHighDateTime) << 32 | kernel.dwLowDateTime) +
                    (static_cast<unsigned long long>(user.dwHighDateTime) << 32 | user.dwLowDateTime);
            PWSTR name = nullptr;
            if (describe && SUCCEEDED(describe(thread, &name)) && name) {
                t.name = utf8(name);
                LocalFree(name);
            }
            out.push_back(std::move(t));
        }
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
    return out;
}

std::vector<ThreadCpu> busiest(const std::vector<ThreadTime>& before, const std::vector<ThreadTime>& after,
                               unsigned long long wall_100ns, size_t count) {
    std::vector<ThreadCpu> out;
    if (wall_100ns == 0) {
        return out;
    }
    std::map<unsigned long, unsigned long long> start;
    for (const ThreadTime& t : before) {
        start[t.id] = t.cpu;
    }
    for (const ThreadTime& t : after) {
        const auto found = start.find(t.id);
        const unsigned long long base = found != start.end() ? found->second : 0;
        if (t.cpu < base) {
            continue;
        }
        out.push_back({t.id, t.name, 100.0 * static_cast<double>(t.cpu - base) / static_cast<double>(wall_100ns)});
    }
    std::sort(out.begin(), out.end(), [](const ThreadCpu& a, const ThreadCpu& b) { return a.cpu_percent > b.cpu_percent; });
    if (out.size() > count) {
        out.resize(count);
    }
    return out;
}

}  // namespace bench::system
