#include "bench/run_safety.h"

#include <windows.h>

#include <cstdio>

#include "bench/json.h"
#include "bench/system_info.h"

namespace bench::run_safety {
namespace {

std::wstring wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

bool exists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string read_all(const std::wstring& path) {
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") == 0 && f) {
        char buffer[4096];
        size_t n;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) {
            text.append(buffer, n);
        }
        std::fclose(f);
    }
    return text;
}

bool write_all(const std::wstring& path, const std::string& text) {
    const std::wstring temp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, temp.c_str(), L"wb") != 0 || !f) {
        return false;
    }
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    return ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

std::vector<std::wstring> files_in(const std::wstring& dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return names;
    }
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            names.emplace_back(data.cFileName);
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return names;
}

// Empties a backup folder of ours (files only, and the extra\ folder).
void clear_dir(const std::wstring& dir) {
    for (const std::wstring& name : files_in(dir + L"\\extra")) {
        DeleteFileW((dir + L"\\extra\\" + name).c_str());
    }
    RemoveDirectoryW((dir + L"\\extra").c_str());
    for (const std::wstring& name : files_in(dir)) {
        DeleteFileW((dir + L"\\" + name).c_str());
    }
}

}  // namespace

bool pending(const std::wstring& marker) { return exists(marker); }

bool begin(const Plan& plan, std::string& error) {
    if (pending(plan.marker)) {
        error = "a previous run was not restored (PENDING_RESTORE.json)";
        return false;
    }
    CreateDirectoryW(plan.backup_dir.c_str(), nullptr);
    clear_dir(plan.backup_dir);
    json::Writer w;
    w.begin_object().string("saves_dir", system::utf8(plan.saves_dir))
        .string("dedicated", system::utf8(plan.dedicated)).string("backup_dir", system::utf8(plan.backup_dir));
    w.begin_array("files");
    std::vector<std::wstring> sources;
    for (const std::wstring& name : files_in(plan.saves_dir)) {
        sources.push_back(plan.saves_dir + L"\\" + name);
    }
    if (!plan.settings_file.empty()) {
        sources.push_back(plan.settings_file);  // may not exist: then "exists": false, removed at restore if created
    }
    int index = 0;
    bool dedicated_seen = false;
    for (const std::wstring& path : sources) {
        const bool present = exists(path);
        const std::wstring copy = plan.backup_dir + L"\\" + std::to_wstring(index++) + L".bak";
        std::string hash;
        if (present) {
            if (!CopyFileW(path.c_str(), copy.c_str(), FALSE)) {
                error = "cannot copy " + system::utf8(path);
                return false;
            }
            hash = system::sha256_file(path);
            if (hash.empty() || system::sha256_file(copy) != hash) {
                error = "copy of " + system::utf8(path) + " does not match";
                return false;
            }
        }
        dedicated_seen = dedicated_seen || path == plan.saves_dir + L"\\" + plan.dedicated;
        w.begin_object().string("path", system::utf8(path)).boolean("exists", present)
            .string("copy", present ? system::utf8(copy) : "").string("sha256", hash).end_object();
    }
    if (!dedicated_seen) {
        // The dedicated slot does not exist yet: record it as absent, so it is removed (moved aside) at restore.
        w.begin_object().string("path", system::utf8(plan.saves_dir + L"\\" + plan.dedicated)).boolean("exists", false)
            .string("copy", "").string("sha256", "").end_object();
    }
    w.end_array().end_object();
    if (!write_all(plan.marker, w.text() + "\n")) {
        error = "cannot write " + system::utf8(plan.marker);
        return false;
    }
    return true;
}

bool restore(const std::wstring& marker, Report& report, std::string& error) {
    report = Report{};
    json::Value root;
    if (!json::parse(read_all(marker), root) || root.type != json::Value::Type::Object) {
        error = "PENDING_RESTORE.json unreadable";
        return false;
    }
    const json::Value* saves_dir = root.find("saves_dir");
    const json::Value* dedicated = root.find("dedicated");
    const json::Value* backup_dir = root.find("backup_dir");
    const json::Value* files = root.find("files");
    if (!saves_dir || !dedicated || !backup_dir || !files || files->type != json::Value::Type::Array) {
        error = "PENDING_RESTORE.json incomplete";
        return false;
    }
    const std::wstring dedicated_path = wide(saves_dir->string) + L"\\" + wide(dedicated->string);
    bool ok = true;
    std::vector<std::wstring> known;
    for (const json::Value& f : files->array) {
        const json::Value* p = f.find("path");
        const json::Value* e = f.find("exists");
        const json::Value* c = f.find("copy");
        const json::Value* h = f.find("sha256");
        if (!p || !e || !c || !h) {
            error = "PENDING_RESTORE.json: bad entry";
            return false;
        }
        const std::wstring path = wide(p->string);
        known.push_back(path);
        const std::string name = system::utf8(path.substr(path.find_last_of(L'\\') + 1));
        if (!e->boolean) {
            if (exists(path)) {
                // Created during the run: move it aside, never delete.
                CreateDirectoryW((wide(backup_dir->string) + L"\\extra").c_str(), nullptr);
                const std::wstring aside = wide(backup_dir->string) + L"\\extra\\" + path.substr(path.find_last_of(L'\\') + 1);
                if (!MoveFileExW(path.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                    error = "cannot move aside " + system::utf8(path);
                    ok = false;
                    continue;
                }
                report.moved.push_back(name);
                if (path != dedicated_path && path.find(L"nier_fsr.json") == std::wstring::npos) {
                    report.unexpected.push_back(name);
                }
            }
            continue;
        }
        if (exists(path) && system::sha256_file(path) == h->string) {
            continue;
        }
        if (!CopyFileW(wide(c->string).c_str(), path.c_str(), FALSE) || system::sha256_file(path) != h->string) {
            error = "cannot restore " + system::utf8(path);
            ok = false;
            continue;
        }
        report.restored.push_back(name);
        if (path != dedicated_path && path.find(L"nier_fsr.json") == std::wstring::npos) {
            report.unexpected.push_back(name);
        }
    }
    // A save file that did not exist at the start: moved aside too.
    for (const std::wstring& name : files_in(wide(saves_dir->string))) {
        const std::wstring path = wide(saves_dir->string) + L"\\" + name;
        bool seen = false;
        for (const std::wstring& k : known) {
            seen = seen || k == path;
        }
        if (!seen) {
            CreateDirectoryW((wide(backup_dir->string) + L"\\extra").c_str(), nullptr);
            const std::wstring aside = wide(backup_dir->string) + L"\\extra\\" + name;
            if (MoveFileExW(path.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                report.moved.push_back(system::utf8(name));
                report.unexpected.push_back(system::utf8(name));
            } else {
                error = "cannot move aside " + system::utf8(path);
                ok = false;
            }
        }
    }
    if (ok) {
        DeleteFileW(marker.c_str());
    }
    return ok;
}

}  // namespace bench::run_safety
