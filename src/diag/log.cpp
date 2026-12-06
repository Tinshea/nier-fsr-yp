#include "diag/log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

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

}  // namespace diag
