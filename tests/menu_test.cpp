// Pose le réglage dans une copie de NAMS.exe chargée sans être exécutée, et vérifie le résultat.
// Usage : menu_test [chemin de NAMS.exe]. Sans chemin, seul le refus d'un programme inconnu est testé.
#include <windows.h>

#include <intrin.h>
#include <malloc.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "menu/menu.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

// Relie les imports de l'image chargée, pour pouvoir exécuter quelques fonctions de calcul de NAMS.
// Le démarrage de NAMS n'a pas eu lieu : ses enregistrements de fin de programme sont ignorés.
int ignore_at_exit(void*, void*) {
    return 0;
}

bool resolve_imports(std::uint8_t* base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* import = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
         import->Name != 0; ++import) {
        const HMODULE library = LoadLibraryA(reinterpret_cast<const char*>(base + import->Name));
        if (library == nullptr) {
            continue;
        }
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + import->OriginalFirstThunk);
        auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + import->FirstThunk);
        for (; names->u1.AddressOfData != 0; ++names, ++addresses) {
            const char* name =
                IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)
                    ? MAKEINTRESOURCEA(IMAGE_ORDINAL64(names->u1.Ordinal))
                    : reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            DWORD protection = 0;
            if (!VirtualProtect(addresses, sizeof(*addresses), PAGE_READWRITE, &protection)) {
                return false;
            }
            const bool at_exit = !IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal) &&
                                 (std::strcmp(name, "_register_onexit_function") == 0 ||
                                  std::strcmp(name, "_crt_atexit") == 0);
            addresses->u1.Function = at_exit ? reinterpret_cast<ULONGLONG>(&ignore_at_exit)
                                             : reinterpret_cast<ULONGLONG>(GetProcAddress(library, name));
            VirtualProtect(addresses, sizeof(*addresses), protection, &protection);
        }
    }
    return true;
}

struct TextTable {
    std::uint64_t root;
    std::uint64_t height;
    std::uint64_t count;
};

const void* find_text(std::uint8_t* base, const char* key) {
    using Find = const void* (*)(std::uint64_t, std::uint64_t, const char*, std::size_t);
    const auto* table = reinterpret_cast<const TextTable*>(base + 0x808630);
    return reinterpret_cast<Find>(base + 0x4638d9)(table->root, table->height, key, std::strlen(key));
}

// Une image chargée à la main n'a pas sa mémoire par thread, que le lecteur de libellés utilise : on la
// lui fournit en occupant la case 0 du tableau TLS du thread le temps des appels à NAMS.
class ImageTls {
public:
    explicit ImageTls(std::uint8_t* base) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const auto* tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY64*>(
            base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress);
        const std::size_t size = static_cast<std::size_t>(tls->EndAddressOfRawData - tls->StartAddressOfRawData);
        block_ = static_cast<std::uint8_t*>(_aligned_malloc(size + tls->SizeOfZeroFill + 64, 64));
        std::memset(block_, 0, size + tls->SizeOfZeroFill + 64);
        std::memcpy(block_, reinterpret_cast<const void*>(tls->StartAddressOfRawData), size);
        DWORD protection = 0;
        auto* index = reinterpret_cast<DWORD*>(tls->AddressOfIndex);
        VirtualProtect(index, sizeof(DWORD), PAGE_READWRITE, &protection);
        *index = 0;
        slots_ = reinterpret_cast<void**>(__readgsqword(0x58));
        previous_ = slots_[0];
        slots_[0] = block_;
    }
    ~ImageTls() { slots_[0] = previous_; }

private:
    std::uint8_t* block_;
    void** slots_;
    void* previous_;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // Réglages écrits comme le fait le launcher : valeurs absentes par défaut, changements relus.
    const auto write_store = [](const char* text) {
        std::FILE* out = nullptr;
        if (fopen_s(&out, "menu_store.json", "wb") != 0) {
            return false;
        }
        std::fputs(text, out);
        std::fclose(out);
        Sleep(20);  // date de modification distincte pour l'écriture suivante
        return true;
    };
    DeleteFileA("menu_store.json");
    menu::set_store(L"menu_store.json");
    CHECK(write_store("{\n  \"upscaler\": \"3.1\",\n  \"sharpness\": \"100\",\n  \"frame_generation\": true\n}"));
    menu::refresh();
    CHECK(menu::fsr_enabled() && !menu::fsr4_enabled() && menu::sharpness() == 1.0f && menu::frame_generation_enabled());
    CHECK(write_store("{\n  \"fsr\": false\n}"));
    menu::refresh();
    CHECK(!menu::fsr_enabled() && menu::fsr4_enabled() && menu::sharpness() == 0.5f && !menu::frame_generation_enabled());
    DeleteFileA("menu_store.json");
    CHECK(write_store("{}"));
    menu::refresh();
    CHECK(menu::fsr_enabled() && menu::mode() == 0);
    CHECK(write_store("{\n  \"mode\": \"balanced\"\n}"));
    menu::refresh();
    CHECK(menu::mode() == 3);
    CHECK(write_store("{\n  \"mode\": \"ultra\"\n}"));
    menu::refresh();
    CHECK(menu::mode() == 5);
    CHECK(write_store("{\n  \"mode\": \"native\"\n}"));
    menu::refresh();
    CHECK(menu::mode() == 1);
    CHECK(write_store("{}"));
    menu::refresh();
    CHECK(menu::mode() == 0);
    // Masque réactif : Auto = actif avec FSR 3.1 seulement ; vitesse des objets active par défaut.
    CHECK(menu::reactive_mask_wanted() == false && menu::object_velocity_enabled());  // FSR 4 par défaut
    CHECK(write_store("{\n  \"upscaler\": \"3.1\"\n}"));
    menu::refresh();
    CHECK(menu::reactive_mask_wanted());
    CHECK(write_store("{\n  \"upscaler\": \"3.1\",\n  \"reactive_mask\": \"off\"\n}"));
    menu::refresh();
    CHECK(!menu::reactive_mask_wanted());
    CHECK(write_store("{\n  \"upscaler\": \"4\",\n  \"reactive_mask\": \"on\",\n  \"object_velocity\": false\n}"));
    menu::refresh();
    CHECK(menu::reactive_mask_wanted() && !menu::object_velocity_enabled());
    CHECK(write_store("{}"));
    menu::refresh();
    CHECK(!menu::reactive_mask_wanted() && menu::object_velocity_enabled());
    CHECK(menu::half_rate_shadows_enabled());  // actif par défaut
    CHECK(write_store("{\n  \"half_rate_shadows\": false\n}"));
    menu::refresh();
    CHECK(!menu::half_rate_shadows_enabled() && menu::worker_sleep_enabled());
    CHECK(menu::shadow_trim_enabled());  // actif par défaut, et quand le fichier n'en parle pas
    CHECK(write_store("{\n  \"shadow_trim\": false\n}"));
    menu::refresh();
    CHECK(!menu::shadow_trim_enabled() && menu::half_rate_shadows_enabled());
    // Génération rapide : active par défaut, et sa clé ne se confond pas avec « frame_generation ».
    CHECK(menu::fast_frame_generation_enabled() && !menu::frame_generation_enabled());
    CHECK(menu::lean_meshes_enabled());  // actifs par défaut
    CHECK(write_store("{\n  \"fast_frame_generation\": false,\n  \"frame_generation\": true\n}"));
    menu::refresh();
    CHECK(!menu::fast_frame_generation_enabled() && menu::frame_generation_enabled());
    CHECK(write_store("{\n  \"lean_meshes\": false\n}"));
    menu::refresh();
    CHECK(!menu::lean_meshes_enabled());
    // Chargement de la carte : actif par défaut, et quand le fichier n'en parle pas.
    CHECK(menu::smooth_loading_enabled());
    CHECK(write_store("{\n  \"smooth_loading\": false\n}"));
    menu::refresh();
    CHECK(!menu::smooth_loading_enabled() && menu::lean_meshes_enabled());
    // Ombres écrites une seule fois : actif par défaut, et quand le fichier n'en parle pas.
    CHECK(menu::shadow_once_enabled());
    CHECK(write_store("{\n  \"shadow_once\": false\n}"));
    menu::refresh();
    CHECK(!menu::shadow_once_enabled() && menu::smooth_loading_enabled());
    // Manettes absentes : coupé par défaut, et quand le fichier n'en parle pas.
    CHECK(!menu::empty_pads_enabled());
    CHECK(write_store("{\n  \"empty_pads\": true\n}"));
    menu::refresh();
    CHECK(menu::empty_pads_enabled());
    // Sauts et pas de mouvement : coupés par défaut, chacun a sa clé.
    CHECK(!menu::jump_control_enabled() && !menu::even_steps_enabled());
    CHECK(write_store("{\n  \"jump_control\": true\n}"));
    menu::refresh();
    CHECK(menu::jump_control_enabled() && !menu::even_steps_enabled() && !menu::empty_pads_enabled());
    CHECK(write_store("{\n  \"even_steps\": true\n}"));
    menu::refresh();
    CHECK(!menu::jump_control_enabled() && menu::even_steps_enabled());
    // Commandes répétées : coupé par défaut.
    CHECK(!menu::skip_repeats_enabled());
    CHECK(write_store("{\n  \"skip_repeats\": true\n}"));
    menu::refresh();
    CHECK(menu::skip_repeats_enabled() && !menu::even_steps_enabled());
    // Mémoire des boutons : coupé par défaut.
    CHECK(!menu::press_memory_enabled());
    CHECK(write_store("{\n  \"press_memory\": true\n}"));
    menu::refresh();
    CHECK(menu::press_memory_enabled() && !menu::skip_repeats_enabled());
    // Vitesse des objets : utile avec FSR ou la génération d'images, pas sans les deux.
    CHECK(write_store("{\n  \"fsr\": false,\n  \"frame_generation\": false\n}"));
    menu::refresh();
    CHECK(menu::object_velocity_enabled() && !menu::object_velocity_needed());
    CHECK(write_store("{\n  \"fsr\": false,\n  \"frame_generation\": true\n}"));
    menu::refresh();
    CHECK(menu::object_velocity_needed());
    CHECK(write_store("{}"));
    menu::refresh();
    DeleteFileA("menu_store.json");

    auto* self = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    CHECK(!menu::install(self));
    if (argc < 2) {
        std::printf("NAMS.exe non fourni : test du menu limité\n");
        return 0;
    }

    HMODULE module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    CHECK(module != nullptr);
    auto* base = reinterpret_cast<std::uint8_t*>(module);
    void* const page_before = *reinterpret_cast<void**>(base + 0x808590);
    CHECK(page_before == base + 0x419067);

    // Comme en jeu : les libellés ont déjà été lus quand le plugin arrive.
    CHECK(resolve_imports(base));
    const ImageTls tls(base);
    TextTable table{};
    reinterpret_cast<void* (*)(TextTable*)>(base + 0x48212a)(&table);
    std::memcpy(base + 0x808630, &table, sizeof(table));
    *reinterpret_cast<std::uint32_t*>(base + 0x808648) = 0;
    CHECK(find_text(base, "fxaa") != nullptr);
    CHECK(find_text(base, "nier_fsr") == nullptr);

    // Menu déjà construit : la ligne FXAA a reçu son numéro de libellé. install doit alors inscrire la nôtre,
    // ce qui consomme un numéro.
    *reinterpret_cast<std::uint32_t*>(base + 0x804be8 + 0x48) = 0;
    const std::uint16_t ids_before = *reinterpret_cast<const std::uint16_t*>(base + 0x930b60);

    CHECK(menu::install(base));
    CHECK(*reinterpret_cast<const std::uint16_t*>(base + 0x930b60) == ids_before + 22);
    CHECK(find_text(base, "nier_fsr") != nullptr);
    CHECK(find_text(base, "nier_fsr4") != nullptr);
    CHECK(find_text(base, "nier_sharpness") != nullptr);
    CHECK(find_text(base, "nier_fg") != nullptr);
    CHECK(find_text(base, "nier_mask") != nullptr);
    CHECK(find_text(base, "nier_velocity") != nullptr);
    CHECK(find_text(base, "nier_shadows") != nullptr);
    CHECK(find_text(base, "nier_trim") != nullptr);
    CHECK(find_text(base, "nier_fg_fast") != nullptr);
    CHECK(find_text(base, "nier_lean") != nullptr);
    CHECK(find_text(base, "nier_loading") != nullptr);
    CHECK(find_text(base, "nier_once") != nullptr);
    CHECK(find_text(base, "nier_pads") != nullptr);
    CHECK(find_text(base, "nier_air") != nullptr);
    CHECK(find_text(base, "nier_even") != nullptr);
    CHECK(find_text(base, "nier_repeats") != nullptr);
    CHECK(find_text(base, "nier_press") != nullptr);
    CHECK(find_text(base, "nier_bench") != nullptr);
    CHECK(!menu::frame_generation_enabled());
    CHECK(find_text(base, "fxaa") != nullptr);
    CHECK(*reinterpret_cast<std::uint32_t*>(base + 0x808648) == 0);
    CHECK(*reinterpret_cast<void**>(base + 0x808590) != page_before);

    // L'instruction qui lit les libellés désigne maintenant notre copie, complétée.
    std::int32_t displacement = 0;
    std::uint32_t length = 0;
    std::memcpy(&displacement, base + 0x482143, 4);
    std::memcpy(&length, base + 0x482151, 4);
    const char* texts = reinterpret_cast<const char*>(base + 0x482147 + displacement);
    CHECK(length > 0xd001);
    CHECK(std::memcmp(texts, base + 0x6b5b28, 0xd001) == 0);
    const std::string added(texts + 0xd001, length - 0xd001);
    CHECK(added.find("[nier_fsr]") != std::string::npos);
    CHECK(added.find("[nier_fsr4]") != std::string::npos);
    CHECK(added.find("name.fr = \"FSR 4\"") != std::string::npos);
    CHECK(added.find("[nier_sharpness.labels]\nall = [\"0%\"") != std::string::npos);

    // La page contient les 4 lignes de NAMS, les 22 nôtres et son échelle de rendu.
    struct Item {
        const std::uint8_t* row;
        const void* const* vtable;
    };
    struct RowList {
        std::size_t capacity;
        Item* items;
        std::size_t count;
    } list{};
    (*reinterpret_cast<void* (**)(RowList*)>(base + 0x808590))(&list);
    CHECK(list.count == 27);
    CHECK(list.items[0].row == base + 0x804be8);
    CHECK(list.items[26].row == base + 0x8048d0);
    // La ligne Benchmark est un bouton, jamais enregistré.
    static int opened = 0;
    menu::set_benchmark_action([] { ++opened; });
    const std::uint8_t* bench = list.items[24].row;
    const auto set = reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[24].vtable[7]);
    const auto read = *reinterpret_cast<std::uint32_t (* const*)(const void*)>(bench + 0x20);
    CHECK(*reinterpret_cast<const std::uint64_t*>(bench + 8) == 2);
    CHECK(read(nullptr) == 0);
    set(bench, 0);
    CHECK(opened == 1 && read(nullptr) == 0);
    set(bench, 1);
    CHECK(GetFileAttributesA("menu_store.json") == INVALID_FILE_ATTRIBUTES);
    set(bench, 1);
    CHECK(opened == 1);
    // La génération rapide s'enregistre, puis se relit.
    const auto set_fast = reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[15].vtable[7]);
    const auto written = [](const char* text) {
        char content[1024] = {};
        std::FILE* in = nullptr;
        if (fopen_s(&in, "menu_store.json", "rb") != 0) {
            return false;
        }
        std::fread(content, 1, sizeof(content) - 1, in);
        std::fclose(in);
        return std::strstr(content, text) != nullptr;
    };
    set_fast(list.items[15].row, 1);
    CHECK(!menu::fast_frame_generation_enabled() && written("\"fast_frame_generation\": false"));
    menu::refresh();
    CHECK(!menu::fast_frame_generation_enabled());  // relu dans le fichier
    Sleep(20);
    set_fast(list.items[15].row, 0);
    menu::refresh();
    CHECK(menu::fast_frame_generation_enabled() && written("\"fast_frame_generation\": true"));
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[16].vtable[7])(list.items[16].row, 1);
    menu::refresh();
    CHECK(!menu::lean_meshes_enabled() && written("\"lean_meshes\": false"));
    CHECK(written("\"smooth_loading\": true"));
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[17].vtable[7])(list.items[17].row, 1);
    menu::refresh();
    CHECK(!menu::smooth_loading_enabled() && !menu::lean_meshes_enabled() && written("\"smooth_loading\": false"));
    const bool once_before = menu::shadow_once_enabled();
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[18].vtable[7])(list.items[18].row, 1);
    menu::refresh();
    CHECK(once_before && !menu::shadow_once_enabled() && !menu::smooth_loading_enabled() && written("\"shadow_once\": false"));
    const bool pads_before = menu::empty_pads_enabled();
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[19].vtable[7])(list.items[19].row, pads_before ? 1 : 0);
    menu::refresh();
    CHECK(menu::empty_pads_enabled() != pads_before && !menu::shadow_once_enabled());
    CHECK(written(pads_before ? "\"empty_pads\": false" : "\"empty_pads\": true"));
    // Fichier tenu par un autre programme au moment d'enregistrer : le réglage est gardé.
    {
        const HANDLE held = CreateFileA("menu_store.json", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        Sleep(20);
        const HANDLE release = CreateThread(nullptr, 0, [](void* file) -> DWORD {
            Sleep(15);
            CloseHandle(file);
            return 0;
        }, held, 0, nullptr);
        reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[19].vtable[7])(list.items[19].row, pads_before ? 0 : 1);
        WaitForSingleObject(release, INFINITE);
        CloseHandle(release);
        menu::refresh();
        CHECK(menu::empty_pads_enabled() == pads_before);
        CHECK(written(pads_before ? "\"empty_pads\": true" : "\"empty_pads\": false"));
    }
    const bool jump_before = menu::jump_control_enabled(), even_before = menu::even_steps_enabled();
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[20].vtable[7])(list.items[20].row, jump_before ? 1 : 0);
    menu::refresh();
    CHECK(menu::jump_control_enabled() != jump_before && menu::even_steps_enabled() == even_before);
    CHECK(written(jump_before ? "\"jump_control\": false" : "\"jump_control\": true"));
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[21].vtable[7])(list.items[21].row, even_before ? 1 : 0);
    menu::refresh();
    CHECK(menu::even_steps_enabled() != even_before && menu::jump_control_enabled() != jump_before);
    CHECK(written(even_before ? "\"even_steps\": false" : "\"even_steps\": true"));
    const bool repeats_before = menu::skip_repeats_enabled();
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[22].vtable[7])(list.items[22].row, repeats_before ? 1 : 0);
    menu::refresh();
    CHECK(menu::skip_repeats_enabled() != repeats_before && menu::even_steps_enabled() != even_before);
    CHECK(written(repeats_before ? "\"skip_repeats\": false" : "\"skip_repeats\": true"));
    const bool press_before = menu::press_memory_enabled();
    Sleep(20);
    reinterpret_cast<void (*)(const void*, std::uint32_t)>(list.items[23].vtable[7])(list.items[23].row, press_before ? 1 : 0);
    menu::refresh();
    CHECK(menu::press_memory_enabled() != press_before && menu::skip_repeats_enabled() != repeats_before);
    CHECK(written(press_before ? "\"press_memory\": false" : "\"press_memory\": true"));
    DeleteFileA("menu_store.json");
    // La ligne de netteté est une liste de 5 choix, à 50 % par défaut.
    const std::uint8_t* sharp = list.items[6].row;
    CHECK(*reinterpret_cast<const std::uint64_t*>(sharp) == 1);
    CHECK(*reinterpret_cast<const std::uint64_t*>(sharp + 8) == 5);
    const auto get = *reinterpret_cast<std::uint32_t (* const*)(const void*)>(sharp + 0x20);
    CHECK(get(nullptr) == 2 && menu::sharpness() == 0.5f);

    // Les libellés complets sont écrits à côté, pour les valider avec un lecteur TOML.
    std::FILE* file = nullptr;
    CHECK(fopen_s(&file, "menu_texts.toml", "wb") == 0);
    std::fwrite(texts, 1, length, file);
    std::fclose(file);

    CHECK(!menu::install(base));  // déjà modifié : on ne touche plus à rien
    return 0;
}
