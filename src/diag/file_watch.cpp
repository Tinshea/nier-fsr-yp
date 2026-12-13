#include "diag/file_watch.h"

#include <atomic>
#include <memory>
#include <shared_mutex>
#include <thread>
#include <unordered_map>

namespace diag::file_watch {
namespace {

struct Entry {
    std::atomic<bool> exists{false};
    std::atomic<unsigned long long> stamp{0};
};

std::shared_mutex g_mutex;
// Jamais détruite : le fil de surveillance la lit encore pendant la fermeture du programme.
std::unordered_map<std::wstring, std::unique_ptr<Entry>>& g_entries = *new std::unordered_map<std::wstring, std::unique_ptr<Entry>>;
std::atomic<bool> g_started{false};

void check(const std::wstring& path, Entry& entry) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        entry.stamp = (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                      data.ftLastWriteTime.dwLowDateTime;
        entry.exists = true;
    } else {
        entry.exists = false;
        entry.stamp = 0;
    }
}

void watcher() {
    for (;;) {
        Sleep(250);
        std::vector<std::pair<std::wstring, Entry*>> list;
        {
            const std::shared_lock lock(g_mutex);
            for (auto& [path, entry] : g_entries) list.emplace_back(path, entry.get());
        }
        for (auto& [path, entry] : list) check(path, *entry);
    }
}

Entry& entry_for(const std::wstring& path) {
    {
        const std::shared_lock lock(g_mutex);
        const auto found = g_entries.find(path);
        if (found != g_entries.end()) return *found->second;
    }
    Entry* entry = nullptr;
    {
        const std::unique_lock lock(g_mutex);
        auto& slot = g_entries[path];
        if (!slot) slot = std::make_unique<Entry>();
        entry = slot.get();
    }
    if (!g_started.exchange(true)) {
        std::thread(watcher).detach();
    }
    return *entry;
}

}  // namespace

bool exists(const std::wstring& path) { return entry_for(path).exists.load(); }

FILETIME stamp(const std::wstring& path) {
    const unsigned long long value = entry_for(path).stamp.load();
    FILETIME out;
    out.dwLowDateTime = static_cast<DWORD>(value);
    out.dwHighDateTime = static_cast<DWORD>(value >> 32);
    return out;
}

}  // namespace diag::file_watch
