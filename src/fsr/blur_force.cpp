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

// Le jeu libère de la mémoire pendant qu'on la lit. Un __try ne suffit pas : NAMS voit la violation d'accès avant lui,
// ouvre sa fenêtre « NieR:Automata has crashed » et tue le jeu quand elle se ferme (b4_s78). Ces deux fonctions échouent
// sans lever d'exception.
std::size_t read_memory(const uint8_t* from, void* to, std::size_t size) {
    SIZE_T copied = 0;
    ReadProcessMemory(GetCurrentProcess(), from, to, size, &copied);  // en partie lisible : `copied` dit jusqu'où
    return copied;
}

// Blur passe de `from` à `to` si le bloc est toujours là.
bool change_blur(uint8_t* at, const uint8_t (&block)[kBlockSize], uint32_t from, uint32_t to) {
    uint8_t now[kBlockSize];
    if (read_memory(at, now, kBlockSize) != kBlockSize || !same_block(now, block) ||
        std::memcmp(now + kBlurInBlock, &from, sizeof(from)) != 0) {
        return false;
    }
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), at + kBlurInBlock, &to, sizeof(to), &written) && written == sizeof(to);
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
    // À part, pour ne pas y retrouver ce qu'on vient de copier.
    auto* const buffer =
        static_cast<uint8_t*>(VirtualAlloc(nullptr, kScanBuffer, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!buffer) {
        return 0;
    }
    std::size_t count = 0;
    const uint8_t* cursor = nullptr;
    MEMORY_BASIC_INFORMATION info{};
    while (count < kMaxHits && VirtualQuery(cursor, &info, sizeof(info)) == sizeof(info)) {
        // Mémoire ordinaire du jeu seulement : les zones partagées avec la carte graphique (write-combined, non mises
        // en cache) sont extrêmement lentes à lire, et les réglages n'y sont pas.
        const DWORD writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const DWORD excluded = PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE;
        if (info.State == MEM_COMMIT && (info.Type == MEM_PRIVATE || info.Type == MEM_IMAGE) &&
            (info.Protect & writable) != 0 && (info.Protect & excluded) == 0 && info.RegionSize <= (512ull << 20) &&
            info.AllocationBase != buffer) {
            count += scan_region(static_cast<const uint8_t*>(info.BaseAddress), info.RegionSize, block, buffer,
                                 hits + count, kMaxHits - count);
        }
        const uint8_t* next = static_cast<const uint8_t*>(info.BaseAddress) + info.RegionSize;
        if (next <= cursor) {
            break;
        }
        cursor = next;
    }
    VirtualFree(buffer, 0, MEM_RELEASE);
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
        read_memory(hits[i] + kBlurInBlock, &value, sizeof(value));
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
            if (known && force_at(known, block) && forced++ < 8) {
                diag::log("Blur : forcé à 1 dans game.bin+0x14222a0 (%llu ms après la swap chain)",
                          static_cast<unsigned long long>(GetTickCount64() - begin));
            }
            for (std::size_t i = 0; i < count; ++i) {
                if (force_at(hits[i], block) && forced++ < 8) {
                    char text[160];
                    diag::log("Blur : forcé à 1 en mémoire (%s)", where(hits[i], text));
                }
            }
        } else if (was_wanted && blur == 0) {
            unsigned released = 0;
            if (known && change_blur(known, block, 1, 0)) ++released;
            for (std::size_t i = 0; i < count; ++i) {
                released += change_blur(hits[i], block, 1, 0) ? 1 : 0;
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

std::size_t scan_region(const uint8_t* base, std::size_t size, const uint8_t (&block)[kBlockSize], uint8_t* buffer,
                        uint8_t** out, std::size_t room) {
    uint32_t first;
    std::memcpy(&first, block, 4);
    std::size_t count = 0;
    // Les morceaux se chevauchent d'un bloc moins un mot : une copie à cheval n'est ni manquée ni comptée deux fois.
    constexpr std::size_t step = kScanBuffer - kBlockSize + 4;
    for (std::size_t start = 0; start < size && count < room; start += step) {
        const std::size_t wanted = size - start < kScanBuffer ? size - start : kScanBuffer;
        const std::size_t got = read_memory(base + start, buffer, wanted);
        for (std::size_t i = 0; i + kBlockSize <= got && count < room; i += 4) {
            uint32_t value;
            std::memcpy(&value, buffer + i, 4);
            if (value == first && same_block(buffer + i, block) && base + start + i != block) {
                out[count++] = const_cast<uint8_t*>(base + start + i);
            }
        }
    }
    return count;
}

bool force_at(uint8_t* at, const uint8_t (&block)[kBlockSize]) { return change_blur(at, block, 0, 1); }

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
