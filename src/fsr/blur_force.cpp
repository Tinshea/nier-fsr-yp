#include "fsr/blur_force.h"

#include <windows.h>

#include <shlobj.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

#include "diag/log.h"

namespace blur_force {
namespace {

std::atomic<bool> g_started{false};
std::atomic<bool> g_wanted{false};

bool same_block(const uint8_t* at, const uint8_t (&block)[kBlockSize]) {
    return std::memcmp(at, block, kBlurInBlock) == 0 &&
           std::memcmp(at + kBlurInBlock + 4, block + kBlurInBlock + 4, kBlockSize - kBlurInBlock - 4) == 0;
}

// Sans objet C++ : une page libérée pendant la lecture lève une exception, rattrapée ici.
std::size_t scan_region(const uint8_t* base, std::size_t size, const uint8_t (&block)[kBlockSize], uint8_t** out,
                        std::size_t room) {
    std::size_t count = 0;
    __try {
        if (size < kBlockSize) {
            return 0;
        }
        uint32_t first;
        std::memcpy(&first, block, 4);
        for (std::size_t i = 0; i + kBlockSize <= size && count < room; i += 4) {
            uint32_t value;
            std::memcpy(&value, base + i, 4);
            if (value == first && same_block(base + i, block)) {
                out[count++] = const_cast<uint8_t*>(base + i);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return count;
}

// Remet Blur à 0 là où il vaut 1 (forçage coupé, Blur coupé dans les réglages du jeu).
bool release_safely(uint8_t* at, const uint8_t (&block)[kBlockSize]) {
    __try {
        if (!same_block(at, block)) {
            return false;
        }
        auto* blur = reinterpret_cast<volatile LONG*>(at + kBlurInBlock);
        return InterlockedCompareExchange(blur, 0, 1) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool force_safely(uint8_t* at, const uint8_t (&block)[kBlockSize]) {
    __try {
        return force_at(at, block);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_settings(uint8_t (&block)[kBlockSize], uint32_t& blur) {
    PWSTR documents = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
        return false;
    }
    const std::wstring path = std::wstring(documents) + L"\\My Games\\NieR_Automata\\SystemData.dat";
    CoTaskMemFree(documents);
    std::ifstream file(path, std::ios::binary);
    uint8_t data[kFileSize + 1] = {};
    file.read(reinterpret_cast<char*>(data), sizeof(data));
    if (file.gcount() != static_cast<std::streamsize>(kFileSize)) {
        return false;
    }
    std::memcpy(block, data + kBlockStart, kBlockSize);
    std::memcpy(&blur, block + kBlurInBlock, 4);
    return blur <= 1;
}

const char* where(const void* address, char (&text)[160]) {
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &module) && module) {
        char name[MAX_PATH] = {};
        GetModuleFileNameA(module, name, MAX_PATH);
        const char* base = std::strrchr(name, '\\');
        std::snprintf(text, sizeof(text), "%s+0x%llx", base ? base + 1 : name,
                      static_cast<unsigned long long>(static_cast<const uint8_t*>(address) -
                                                      reinterpret_cast<const uint8_t*>(module)));
    } else {
        std::snprintf(text, sizeof(text), "tas %p", address);
    }
    return text;
}

constexpr std::size_t kMaxHits = 16;

std::size_t scan_all(const uint8_t (&block)[kBlockSize], uint8_t* (&hits)[kMaxHits]) {
    std::size_t count = 0;
    const uint8_t* cursor = nullptr;
    MEMORY_BASIC_INFORMATION info{};
    while (count < kMaxHits && VirtualQuery(cursor, &info, sizeof(info)) == sizeof(info)) {
        // Mémoire ordinaire du jeu seulement : les zones partagées avec la carte graphique (write-combined, non mises
        // en cache) sont extrêmement lentes à lire, et les réglages n'y sont pas.
        const DWORD writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const DWORD excluded = PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE;
        if (info.State == MEM_COMMIT && (info.Type == MEM_PRIVATE || info.Type == MEM_IMAGE) &&
            (info.Protect & writable) != 0 && (info.Protect & excluded) == 0 && info.RegionSize <= (512ull << 20)) {
            count += scan_region(static_cast<const uint8_t*>(info.BaseAddress), info.RegionSize, block, hits + count,
                                 kMaxHits - count);
        }
        const uint8_t* next = static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize;
        if (next <= cursor) {
            break;
        }
        cursor = next;
    }
    return count;
}

void run() {
    uint8_t block[kBlockSize];
    uint32_t blur = 0;
    if (!read_settings(block, blur)) {
        diag::log("Blur : SystemData.dat illisible ou inattendu, rien n'est forcé");
        return;
    }
    uint8_t* hits[kMaxHits] = {};
    diag::log("Blur : recherche des réglages du jeu en mémoire (forçage %s)", g_wanted ? "demandé" : "non demandé");
    const ULONGLONG begin = GetTickCount64();
    std::size_t count = scan_all(block, hits);
    diag::log("Blur : option du jeu %s dans SystemData.dat ; %zu copie(s) des réglages en mémoire (recherche %llu ms)",
              blur ? "activée" : "coupée", count, static_cast<unsigned long long>(GetTickCount64() - begin));
    for (std::size_t i = 0; i < count; ++i) {
        char text[160];
        uint32_t value = 0;
        std::memcpy(&value, hits[i] + kBlurInBlock, 4);
        diag::log("Blur : copie %zu à %s, valeur %u", i + 1, where(hits[i], text), value);
    }
    uint8_t* const known = [] {
        auto* game = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"game.bin"));
        return game ? game + 0x14222a0 : nullptr;
    }();
    // Les 3 premières minutes, le jeu recharge ses réglages : vérification toutes les 20 ms, puis toutes les 500 ms.
    // Le jeu peut créer d'autres copies plus tard (menu Options) : nouvelle recherche toutes les 30 s.
    unsigned forced = 0;
    bool was_wanted = false;
    ULONGLONG last_scan = GetTickCount64();
    for (;;) {
        const bool wanted = g_wanted.load();
        if (wanted) {
            if (known && force_safely(known, block) && forced++ < 8) {
                diag::log("Blur : forcé à 1 dans game.bin+0x14222a0 (%llu ms après la swap chain)",
                          static_cast<unsigned long long>(GetTickCount64() - begin));
            }
            for (std::size_t i = 0; i < count; ++i) {
                if (force_safely(hits[i], block) && forced++ < 8) {
                    char text[160];
                    diag::log("Blur : forcé à 1 en mémoire (%s)", where(hits[i], text));
                }
            }
        } else if (was_wanted && blur == 0) {
            unsigned released = 0;
            if (known && release_safely(known, block)) ++released;
            for (std::size_t i = 0; i < count; ++i) {
                released += release_safely(hits[i], block) ? 1 : 0;
            }
            diag::log("Blur : forçage coupé, %u copie(s) remise(s) à 0", released);
        }
        was_wanted = wanted;
        Sleep(GetTickCount64() - begin < 180000 ? 20 : 500);
        if (GetTickCount64() - last_scan > 30000) {
            last_scan = GetTickCount64();
            uint8_t* again[kMaxHits] = {};
            const std::size_t found = scan_all(block, again);
            if (found != count) {
                diag::log("Blur : %zu copie(s) des réglages en mémoire (avant : %zu)", found, count);
            }
            std::memcpy(hits, again, sizeof(hits));
            count = found;
        }
    }
}

}  // namespace

std::vector<std::size_t> find(const uint8_t* memory, std::size_t size, const uint8_t (&block)[kBlockSize]) {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i + kBlockSize <= size; i += 4) {
        if (same_block(memory + i, block)) {
            found.push_back(i);
        }
    }
    return found;
}

bool force_at(uint8_t* at, const uint8_t (&block)[kBlockSize]) {
    if (!same_block(at, block)) {
        return false;
    }
    auto* blur = reinterpret_cast<volatile LONG*>(at + kBlurInBlock);
    return InterlockedCompareExchange(blur, 1, 0) == 0;
}

void start(bool wanted) {
    g_wanted = wanted;
    if (g_started.exchange(true)) {
        return;
    }
    std::thread(run).detach();
}

void set_wanted(bool wanted) {
    if (g_wanted.exchange(wanted) != wanted) {
        diag::log("Blur : forçage %s en cours de partie", wanted ? "activé" : "coupé");
    }
}

}  // namespace blur_force
