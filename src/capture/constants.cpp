#include "capture/constants.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>
#include <string_view>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <vector>

#include "diag/log.h"

namespace capture::constants {
namespace {

constexpr size_t kMaxBytes = 4096;
constexpr size_t kMaxRecords = 6000;
// Chaque lecture coûte cher (mémoire non cachée) : un relevé trop long déclenche le chien de garde de NAMS.
constexpr size_t kMaxReads = 20000;

struct Buffer {
    UINT64 size;
    const unsigned char* data;
};

// Lu par tous les fils du jeu à la fois (tri et tour de rôle des ombres) : lecture partagée.
std::shared_mutex g_buffers_mutex;
std::map<D3D12_GPU_VIRTUAL_ADDRESS, Buffer> g_buffers;
std::atomic<unsigned> g_buffers_version{1};  // change après chaque modification de g_buffers
std::mutex g_mutex;  // protège le relevé ; pris avant g_buffers_mutex
std::set<size_t> g_seen;
std::vector<char> g_output;
size_t g_records = 0;
unsigned g_unreadable = 0;
size_t g_reads = 0;
ULONGLONG g_started = 0;

// Le jeu peut avoir libéré un tampon. Un __try ne suffit pas : NAMS intercepte toute violation d'accès
// avant lui et fige le jeu. ReadProcessMemory échoue sans lever d'exception.
bool safe_copy(void* target, const void* source, size_t size) {
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), source, target, size, &copied) && copied == size;
}

}  // namespace

void on_buffer(ID3D12Resource* buffer, const D3D12_RESOURCE_DESC& desc) {
    void* data = nullptr;
    // Échoue sur la mémoire propre à la carte graphique : ces tampons ne nous concernent pas.
    if (FAILED(buffer->Map(0, nullptr, &data)) || data == nullptr) {
        return;
    }
    track(buffer->GetGPUVirtualAddress(), desc.Width, data);
}

void track(D3D12_GPU_VIRTUAL_ADDRESS address, UINT64 size, const void* data) {
    const std::unique_lock lock(g_buffers_mutex);
    // Les libérations ne nous sont pas signalées : un nouveau tampon remplace tout ce qu'il recouvre,
    // sinon un ancien placé à une adresse plus haute serait choisi à sa place.
    auto first = g_buffers.lower_bound(address);
    if (first != g_buffers.begin()) {
        const auto before = std::prev(first);
        if (before->first + before->second.size > address) {
            first = before;
        }
    }
    g_buffers.erase(first, g_buffers.lower_bound(address + size));
    g_buffers[address] = {size, static_cast<const unsigned char*>(data)};
    g_buffers_version.fetch_add(1, std::memory_order_release);
}

bool read(D3D12_GPU_VIRTUAL_ADDRESS address, void* out, size_t size) {
    // Les lectures d'un fil tombent presque toutes dans le même tampon : le dernier trouvé est gardé sous la main.
    struct Last {
        unsigned version;
        D3D12_GPU_VIRTUAL_ADDRESS begin;
        Buffer buffer;
    };
    static thread_local Last last{};
    const unsigned char* data = nullptr;
    const unsigned version = g_buffers_version.load(std::memory_order_acquire);
    if (last.version == version && address >= last.begin && address - last.begin < last.buffer.size) {
        const UINT64 offset = address - last.begin;
        if (offset + size > last.buffer.size) {
            return false;
        }
        data = last.buffer.data + offset;
    } else {
        const std::shared_lock lock(g_buffers_mutex);
        auto found = g_buffers.upper_bound(address);
        if (found == g_buffers.begin()) {
            return false;
        }
        --found;
        const UINT64 offset = address - found->first;
        if (offset + size > found->second.size) {
            return false;
        }
        data = found->second.data + offset;
        last = {version, found->first, found->second};
    }
    // Hors du verrou : la copie est la partie lente, et elle supporte un tampon libéré entre-temps.
    return safe_copy(out, data, size);
}

void begin() {
    const std::lock_guard lock(g_mutex);
    g_seen.clear();
    g_output.clear();
    g_records = 0;
    g_unreadable = 0;
    g_reads = 0;
    g_started = GetTickCount64();
}

void record(int frame, const std::string& context, const char* kind, unsigned root,
            D3D12_GPU_VIRTUAL_ADDRESS address) {
    const std::lock_guard lock(g_mutex);
    if (g_records >= kMaxRecords || g_reads >= kMaxReads) {
        return;
    }
    const std::shared_lock buffers(g_buffers_mutex);
    auto found = g_buffers.upper_bound(address);
    if (found == g_buffers.begin()) {
        ++g_unreadable;
        return;
    }
    --found;
    const UINT64 offset = address - found->first;
    if (offset >= found->second.size) {
        ++g_unreadable;
        return;
    }
    const size_t length = static_cast<size_t>(std::min<UINT64>(kMaxBytes, found->second.size - offset));
    char bytes[kMaxBytes];
    ++g_reads;
    if (!safe_copy(bytes, found->second.data + offset, length)) {
        ++g_unreadable;
        return;
    }
    // Un même contenu n'est gardé qu'une fois par image et par emplacement.
    const size_t key = std::hash<std::string_view>{}(std::string_view(bytes, std::min<size_t>(length, 512))) ^
                       (static_cast<size_t>(frame) << 1) ^ (static_cast<size_t>(root) << 8) ^
                       std::hash<std::string>{}(context + kind);
    if (!g_seen.insert(key).second) {
        return;
    }
    char header[512];
    const int header_length =
        std::snprintf(header, sizeof(header), "%d\t%s\t%u\t%llu\t%zu\t%s\n", frame, kind, root,
                      static_cast<unsigned long long>(address), length, context.c_str());
    if (header_length <= 0 || header_length >= static_cast<int>(sizeof(header))) {
        return;
    }
    g_output.insert(g_output.end(), header, header + header_length);
    g_output.insert(g_output.end(), bytes, bytes + length);
    ++g_records;
}

void write(int capture_index) {
    const std::lock_guard lock(g_mutex);
    const std::shared_lock buffers(g_buffers_mutex);
    const std::wstring path = diag::directory() + L"nier_fsr_cb_" + std::to_wstring(capture_index) + L".bin";
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") == 0 && file != nullptr) {
        std::fwrite(g_output.data(), 1, g_output.size(), file);
        std::fclose(file);
    }
    diag::log("constantes : %zu blocs (%zu octets), %zu lectures, %u illisibles, %zu tampons suivis, %llu ms",
              g_records, g_output.size(), g_reads, g_unreadable, g_buffers.size(), GetTickCount64() - g_started);
    g_output.clear();
}

}  // namespace capture::constants
