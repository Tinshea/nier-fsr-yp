#include "menu/menu.h"

#include <windows.h>

#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "diag/log.h"
#include "diag/file_watch.h"

namespace menu {
namespace {

// Adresses relatives à la base de NAMS.exe (SDK 0x40001, voir notes/menu.md).
constexpr std::size_t kBuildRows = 0x41908b;      // construit la liste des lignes d'une page
constexpr std::size_t kPageFunction = 0x419067;   // lignes de la page « Anticrénelage »
constexpr std::size_t kPagePointer = 0x808590;    // pointeur vers la fonction ci-dessus (.data)
constexpr std::size_t kRows = 0x804be8;           // fiches fxaa et correctifs MSAA
constexpr std::size_t kRowVtable = 0x6b5ad8;      // méthodes communes aux fiches
constexpr std::size_t kTexts = 0x6b5b28;          // libellés du menu (TOML)
constexpr std::size_t kTextsLea = 0x482140;       // lea rdx, [libellés]
constexpr std::size_t kTextsLength = 0x48214f;    // mov r8d, longueur
constexpr std::size_t kTextsState = 0x808648;     // 3 tant que les libellés ne sont pas lus
// Table des libellés (BTreeMap de 24 octets). Avant la première lecture, la même case contient la fonction
// qui la fabrique : on ne remet donc jamais l'indicateur à 3, NAMS exécuterait des données.
constexpr std::size_t kTextsTable = 0x808630;
constexpr std::size_t kLoadTexts = 0x48212a;      // lit les libellés et renvoie la table
constexpr std::size_t kFindText = 0x4638d9;       // cherche une clé dans la table
constexpr std::size_t kRegisterPage = 0x481328;   // inscrit les lignes d'une page (libellés et registre)
constexpr std::size_t kImageEnd = 0x809000;
constexpr std::uint32_t kTextsSize = 0xd001;
constexpr std::size_t kRowSize = 0x50;
constexpr std::size_t kOriginalRows = 4;
constexpr std::size_t kVtableSize = 10;

// Nos lignes, ajoutées sous celles de NAMS : On/Off, ou liste de choix.
struct Setting {
    const char* key;  // clé du libellé
    const char* name;
    const char* help_english;
    const char* help_french;
    const char* labels;       // choix d'une liste, au format TOML ; nul pour un On/Off
    std::uint32_t choices;    // nombre de choix
    std::uint32_t standard;   // choix par défaut (On/Off : 0 = On)
};

#if NIER_FSR_BENCH
constexpr std::size_t kOurRows = 22;
#else
constexpr std::size_t kOurRows = 20;
#endif
constexpr std::size_t kBenchRow = 20;
static_assert(kBenchRowIndex == kOriginalRows + kBenchRow);
constexpr Setting kSettings[kOurRows] = {
    {"nier_fsr", "FSR", "AMD FSR anti-aliasing and upscaling from the nier_fsr plugin.",
     "Anticrénelage et agrandissement AMD FSR du plugin nier_fsr.", nullptr, 2, 0},
    {"nier_fsr4", "FSR 4", "On: FSR 4. Off: FSR 3.1, cheaper.", "On : FSR 4. Off : FSR 3.1, moins coûteux.",
     nullptr, 2, 0},
    {"nier_sharpness", "FSR Sharpness", "Detail sharpening applied by FSR.",
     "Renforcement des détails appliqué par FSR.", R"(["0%", "25%", "50%", "75%", "100%"])", 5, 2},
    {"nier_fg", "Frame Generation",
     "AMD frame generation (experimental), with or without FSR. With FSR off, the game keeps its own full-resolution "
     "image. Applies right away. Keep AFMF off.",
     "Génération d'images AMD (expérimental), avec ou sans FSR. Sans FSR, le jeu garde son image d'origine en pleine "
     "résolution. Appliqué tout de suite. Laisser AFMF coupé.", nullptr, 2, 1},
    {"nier_mode", "FSR Mode",
     "Render resolution mode, applied within a second. Off keeps the NAMS render scale; the others render a smaller area "
     "and need the NAMS render scale at 1.",
     "Mode de résolution de rendu, appliqué en une seconde. Off garde l'échelle de rendu de NAMS ; les autres "
     "dessinent une zone plus petite et demandent l'échelle de rendu de NAMS à 1.",
     R"(["Off", "Native AA", "Quality", "Balanced", "Performance", "Ultra Performance"])", 6, 0},
    {"nier_mask", "FSR Reactive Mask",
     "Reactive mask for transparent effects (sparks, smoke): less ghosting. Auto: On with FSR 3.1, Off with FSR 4.",
     "Masque réactif pour les effets transparents (étincelles, fumée) : moins de traînées. Auto : actif avec "
     "FSR 3.1, coupé avec FSR 4.",
     R"(["Auto", "On", "Off"])", 3, 0},
    {"nier_velocity", "FSR Object Velocity",
     "Gives FSR and frame generation the real motion of 2B and enemies: less smearing, mostly when running "
     "sideways. The plugin turns on the game's Blur internally (nothing saved) and removes its motion blur. Applied "
     "within a second.",
     "Donne à FSR et à la génération d'images le vrai mouvement de 2B et des ennemis : moins de traînées, surtout "
     "en courant de côté. Le plugin active Blur dans le jeu en interne (rien n'est enregistré) et retire son flou "
     "de mouvement. Appliqué en une seconde.",
     nullptr, 2, 0},
    {"nier_pool", "Memory Pool",
     "Keeps graphics memory reserved ahead for the game's textures and buffers: far fewer hitches when new areas "
     "and enemies load. Uses about 2 GB of video memory. Applies to what the game loads next.",
     "Garde de la mémoire graphique réservée d'avance pour les textures et tampons du jeu : beaucoup moins "
     "d'à-coups quand de nouveaux lieux et ennemis se chargent. Utilise environ 2 Go de mémoire vidéo. "
     "S'applique à ce que le jeu charge ensuite.",
     nullptr, 2, 0},
    {"nier_workers", "Idle Worker Sleep",
     "Lets two NAMS rendering threads sleep when they have no work instead of spinning: frees about one CPU core "
     "(less heat and power). No change in FPS measured.",
     "Laisse deux fils de rendu de NAMS dormir quand ils n'ont pas de travail au lieu de tourner en boucle : "
     "libère environ un cœur du processeur (moins de chaleur et de consommation). Aucun changement de FPS mesuré.",
     nullptr, 2, 0},
    {"nier_shadows", "Half-Rate Distant Shadows",
     "Redraws the two farthest shadow areas in turn, one per frame: more FPS. Still shadows stay in place; the distant "
     "shadow of something moving is one frame late. Near shadows are not changed. Works with FSR or frame generation "
     "on. Applied right away.",
     "Redessine les deux zones d'ombre les plus lointaines à tour de rôle, une par image : plus de FPS. Les ombres "
     "fixes restent en place ; au loin, l'ombre de ce qui bouge a une image de retard. Les ombres proches ne changent "
     "pas. Fonctionne avec FSR ou la génération d'images. Appliqué tout de suite.",
     nullptr, 2, 0},
    {"nier_trim", "Skip Unseen Shadow Objects",
     "Does not draw scenery that lies entirely outside a shadow area, where it cannot be seen: about 2% more FPS, same "
     "image. Works with FSR or frame generation on. Off applies right away; On applies at the next launch if the game "
     "started with it off.",
     "Ne dessine pas le décor entièrement en dehors d'une zone d'ombre, où il ne peut pas se voir : environ 2 % de FPS "
     "en plus, même image. Fonctionne avec FSR ou la génération d'images. Désactivé tout de suite ; activé au prochain lancement si le jeu "
     "a démarré sans.",
     nullptr, 2, 0},
    {"nier_fg_fast", "Fast Frame Generation",
     "With FSR off, frame generation works from depth and motion 1.5 times smaller per side: about 10% more FPS measured. "
     "Only the generated frames change: thin edges may be a little less precise in motion. No effect with FSR on. "
     "Applied right away.",
     "Sans FSR, la génération d'images travaille sur une profondeur et des mouvements 1,5 fois plus petits par côté : "
     "environ 10 % de FPS en plus, mesurés. Seules les images générées changent : les bords fins peuvent être un peu "
     "moins précis en mouvement. Sans effet avec FSR. Appliqué tout de suite.",
     nullptr, 2, 0},
    {"nier_lean", "Lighter Shadow Models",
     "Draws the shadows and the depth of fixed scenery from lighter copies of the models, without duplicate points: same "
     "shapes, 0 to 4% more FPS measured depending on the place. Uses up to 192 MB of video memory. Needs Skip Unseen "
     "Shadow Objects on. Applied right away.",
     "Dessine les ombres et la profondeur du décor fixe avec des copies allégées des modèles, sans points en double : "
     "mêmes formes, 0 à 4 % de FPS en plus mesurés selon le lieu. Utilise jusqu'à 192 Mo de mémoire vidéo. Demande que "
     "Skip Unseen Shadow Objects soit activé. Appliqué tout de suite.",
     nullptr, 2, 0},
    {"nier_loading", "Smoother Map Loading",
     "Skips a useless clearing of memory when the game loads map files: about 15 hitches per benchmark "
     "become 1. Average FPS hardly changes. Applied right away.",
     "Évite un effacement de mémoire inutile quand le jeu charge les fichiers de la carte : environ 15 "
     "à-coups par benchmark deviennent 1. Les FPS moyens ne changent presque pas. Appliqué tout de suite.",
     nullptr, 2, 0},
    {"nier_once", "Single-Pass Shadows",
     "The game writes its shadows into two textures; this writes them once. About 3% more FPS measured. "
     "Shadows on transparent surfaces may look slightly different. Needs FSR or Frame Generation. Applied right away.",
     "Le jeu écrit ses ombres dans deux textures ; ceci les écrit une seule fois. Environ 3 % de FPS en "
     "plus mesurés. Les ombres sur les surfaces transparentes peuvent changer un peu. Demande FSR ou Frame Generation. "
     "Appliqué tout de suite.",
     nullptr, 2, 0},
    {"nier_pads", "Skip Empty Controller Slots",
     "Experimental. Every frame, the game searches for four controllers, even unplugged ones; this searches for the "
     "missing ones once a second. At best 1 to 2% more FPS, not measured yet. A controller plugged in while playing is seen "
     "within a second. Applied right away.",
     "Expérimental. À chaque image, le jeu cherche quatre manettes, même débranchées ; ceci ne cherche les absentes "
     "qu'une fois par seconde. Au mieux 1 à 2 % de FPS en plus, pas encore mesuré. Une manette branchée en cours de jeu "
     "est vue en une seconde. Appliqué tout de suite.",
     nullptr, 2, 1},
    {"nier_air", "60 FPS Jump Control",
     "Experimental. Above 60 FPS, the game slows your jumps down too fast, and some may become too short; this gives them "
     "back the control they have at 60 FPS. Does not change the FPS. Applied right away.",
     "Expérimental. Au-dessus de 60 FPS, le jeu freine trop vite les sauts, et certains peuvent devenir trop courts ; ceci "
     "leur rend le contrôle qu'ils ont à 60 FPS. Ne change pas les FPS. Appliqué tout de suite.",
     nullptr, 2, 1},
    {"nier_even", "Even Motion Steps",
     "Experimental. The game moves by a slightly different step every frame; this evens the steps out, for a "
     "steadier motion. Does not change the FPS. Applied right away.",
     "Expérimental. À chaque image, le jeu avance d'un pas un peu différent ; ceci régularise ces pas, pour un "
     "mouvement plus constant. Ne change pas les FPS. Appliqué tout de suite.",
     nullptr, 2, 1},
    {"nier_repeats", "Skip Repeated Commands",
     "Experimental. One in five commands the game sends to NAMS sets what is already set; this leaves them out, after a "
     "check of a few seconds. At best 1 to 2% more FPS, not measured yet. Applied right away.",
     "Expérimental. Une commande sur cinq envoyée par le jeu à NAMS règle ce qui l'est déjà ; ceci les supprime, après une "
     "vérification de quelques secondes. Au mieux 1 à 2 % de FPS en plus, pas encore mesuré. Appliqué tout de suite.",
     nullptr, 2, 1},
    {"nier_press", "60 FPS Button Memory",
     "Experimental. The game remembers a button pressed a little early, but forgets it faster as the FPS rise; this keeps "
     "it as long as at 60 FPS, for dodges and attacks. Does not change the FPS. Applied right away.",
     "Expérimental. Le jeu retient un bouton pressé un peu en avance, mais l'oublie plus vite quand les FPS montent ; ceci "
     "le garde aussi longtemps qu'à 60 FPS, pour les esquives et les attaques. Ne change pas les FPS. Appliqué tout de suite.",
     nullptr, 2, 1},
#if NIER_FSR_BENCH
    {"nier_bench", "Benchmark",
     "Press to start the benchmark (about five minutes, no save needed).",
     "Appuyer pour lancer le benchmark (environ cinq minutes, sans sauvegarde).",
     R"([" ", " "])", 2, 0},
    {"nier_results", "Benchmark Results",
     "Press to see the results: frame times, sensors, diagnosis, system and history.",
     "Appuyer pour voir les résultats : temps d'image, capteurs, diagnostic, configuration et historique.",
     R"([" ", " "])", 2, 0},
#endif
};
// Dernière ligne de la page : l'« Échelle de rendu » de NAMS elle-même (qualité de l'agrandissement FSR).
constexpr std::size_t kRenderScaleRow = 0x8048d0;
constexpr std::size_t kPageRows = kOriginalRows + kOurRows + 1;
static_assert(kOurRows != 22 || kBenchPageRows == kPageRows);

struct RowList {
    std::size_t capacity;
    struct Item {
        const void* row;
        const void* const* vtable;
    }* items;
    std::size_t count;
};

using BuildRows = void* (*)(RowList* out, const void* begin, const void* end);

struct TextTable {
    std::uint64_t root;
    std::uint64_t height;
    std::uint64_t count;
};

using LoadTexts = void* (*)(TextTable* out);
using FindText = const void* (*)(std::uint64_t root, std::uint64_t height, const char* key, std::size_t length);

// Une page est une structure dont le premier champ construit la liste de ses lignes.
struct Page {
    void* (*rows)(RowList* out);
};

// Liste des pages déjà parcourues, au format Vec de NAMS (capacité, pointeur, nombre).
struct Visited {
    std::size_t capacity;
    std::uintptr_t items;
    std::size_t count;
};

using RegisterPage = void (*)(const Page* page, Visited* visited);

std::uint8_t* g_base = nullptr;
alignas(8) std::uint8_t g_rows[kPageRows][kRowSize];
const void* g_vtable[kOurRows][kVtableSize];
std::atomic<bool> g_bench_row_seen{false};
// Numéro du choix de chaque ligne.
std::atomic<std::uint32_t> g_values[kOurRows] = {kSettings[0].standard, kSettings[1].standard, kSettings[2].standard,
                                               kSettings[3].standard, kSettings[4].standard, kSettings[5].standard,
                                               kSettings[6].standard, kSettings[7].standard, kSettings[8].standard,
                                               kSettings[9].standard, kSettings[10].standard, kSettings[11].standard,
                                               kSettings[12].standard, kSettings[13].standard, kSettings[14].standard,
                                               kSettings[15].standard, kSettings[16].standard, kSettings[17].standard,
                                               kSettings[18].standard, kSettings[19].standard
#if NIER_FSR_BENCH
                                               ,
                                               kSettings[20].standard, kSettings[21].standard
#endif
};
void (*g_benchmark_action)() = nullptr;

// Réglages partagés avec le launcher YP : NAMS écrit ce fichier d'après notre descripteur
// (settings/nier_fsr.config.json), le menu du jeu aussi.
std::mutex g_store_mutex;
std::wstring g_store;
FILETIME g_stamp{};

bool is_folder(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Dossier `nams` du jeu, désigné par --nier-path ; sinon à côté du dossier courant (<jeu>\data).
std::wstring default_store() {
    std::vector<std::wstring> games;
    int count = 0;
    if (wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i + 1 < count; ++i) {
            if (std::wcscmp(arguments[i], L"--nier-path") == 0) {
                games.push_back(arguments[i + 1]);
            }
        }
        LocalFree(arguments);
    }
    games.push_back(L"..");
    for (const std::wstring& game : games) {
        if (is_folder(game + L"\\nams")) {
            return game + L"\\nams\\_internal\\nier_fsr.json";
        }
    }
    return diag::directory() + L"nier_fsr.settings.json";
}

// Début de la valeur de `name`, ou nul.
const char* value_of(const char* text, const char* name) {
    const std::string quoted = std::string("\"") + name + "\"";
    const char* found = std::strstr(text, quoted.c_str());
    if (found == nullptr) {
        return nullptr;
    }
    found += quoted.size();
    return found + std::strspn(found, " :\t\r\n\"");
}

// Valeurs de « mode » dans nier_fsr.json, dans l'ordre des choix.
constexpr std::uint32_t kModeCount = 6;
constexpr const char* kModeNames[kModeCount] = {"off", "native", "quality", "balanced", "performance", "ultra"};
// Valeurs de « reactive_mask » : Auto, On, Off.
constexpr std::uint32_t kMaskCount = 3;
constexpr const char* kMaskNames[kMaskCount] = {"auto", "on", "off"};

// Une valeur absente reprend le choix par défaut : NAMS n'écrit que ce qui a été réglé.
void apply(const char* text) {
    std::uint32_t values[kOurRows];
    for (std::size_t i = 0; i < kOurRows; ++i) {
        values[i] = kSettings[i].standard;
    }
    if (const char* v = value_of(text, "fsr")) {
        values[0] = std::strncmp(v, "false", 5) == 0 ? 1u : 0u;
    }
    if (const char* v = value_of(text, "upscaler")) {
        values[1] = *v == '3' ? 1u : 0u;
    }
    if (const char* v = value_of(text, "sharpness")) {
        const int percent = std::atoi(v);
        if (percent >= 0 && percent <= 100) {
            values[2] = static_cast<std::uint32_t>((percent + 12) / 25);
        }
    }
    if (const char* v = value_of(text, "frame_generation")) {
        values[3] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "mode")) {
        for (std::uint32_t i = 0; i < kModeCount; ++i) {
            if (std::strncmp(v, kModeNames[i], std::strlen(kModeNames[i])) == 0) {
                values[4] = i;
            }
        }
    }
    if (const char* v = value_of(text, "reactive_mask")) {
        for (std::uint32_t i = 0; i < kMaskCount; ++i) {
            if (std::strncmp(v, kMaskNames[i], std::strlen(kMaskNames[i])) == 0) {
                values[5] = i;
            }
        }
    }
    if (const char* v = value_of(text, "object_velocity")) {
        values[6] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "memory_pool")) {
        values[7] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "worker_sleep")) {
        values[8] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "half_rate_shadows")) {
        values[9] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "shadow_trim")) {
        values[10] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "fast_frame_generation")) {
        values[11] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "lean_meshes")) {
        values[12] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "smooth_loading")) {
        values[13] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "shadow_once")) {
        values[14] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "empty_pads")) {
        values[15] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "jump_control")) {
        values[16] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "even_steps")) {
        values[17] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "skip_repeats")) {
        values[18] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    if (const char* v = value_of(text, "press_memory")) {
        values[19] = std::strncmp(v, "true", 4) == 0 ? 0u : 1u;
    }
    for (std::size_t i = 0; i < kOurRows; ++i) {
        g_values[i] = values[i];
    }
}

// Relit le fichier s'il a changé. g_store_mutex est tenu.
void read_store() {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(g_store.c_str(), GetFileExInfoStandard, &data) ||
        CompareFileTime(&data.ftLastWriteTime, &g_stamp) == 0) {
        return;
    }
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, g_store.c_str(), L"rb") != 0 || file == nullptr) {
        return;
    }
    char text[1024] = {};
    std::fread(text, 1, sizeof(text) - 1, file);
    std::fclose(file);
    if (std::strchr(text, '}') == nullptr) {
        return;  // écriture en cours : on relira
    }
    g_stamp = data.ftLastWriteTime;
    apply(text);
}

void save_value() {
    const std::lock_guard lock(g_store_mutex);
    const std::wstring temporary = g_store + L".tmp";
    if (const std::size_t folder = g_store.find_last_of(L"\\/"); folder != std::wstring::npos) {
        CreateDirectoryW(g_store.substr(0, folder).c_str(), nullptr);
    }
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, temporary.c_str(), L"wb") != 0 || file == nullptr) {
        diag::log("menu : impossible d'écrire les réglages");
        return;
    }
    std::fprintf(file,
                 "{\n  \"fsr\": %s,\n  \"upscaler\": \"%s\",\n  \"sharpness\": \"%u\",\n  \"frame_generation\": %s,\n  \"mode\": \"%s\",\n  \"reactive_mask\": \"%s\",\n  \"object_velocity\": %s,\n  \"memory_pool\": %s,\n  \"worker_sleep\": %s,\n  \"half_rate_shadows\": %s,\n  \"shadow_trim\": %s,\n  \"fast_frame_generation\": %s,\n  \"lean_meshes\": %s,\n  \"smooth_loading\": %s,\n  \"shadow_once\": %s,\n  \"empty_pads\": %s,\n  \"jump_control\": %s,\n  \"even_steps\": %s,\n  \"skip_repeats\": %s,\n  \"press_memory\": %s\n}\n",
                 g_values[0] == 0 ? "true" : "false", g_values[1] == 0 ? "4" : "3.1", g_values[2].load() * 25,
                 g_values[3] == 0 ? "true" : "false", kModeNames[g_values[4].load() < kModeCount ? g_values[4].load() : 0],
                 kMaskNames[g_values[5].load() < kMaskCount ? g_values[5].load() : 0],
                 g_values[6] == 0 ? "true" : "false", g_values[7] == 0 ? "true" : "false",
                 g_values[8] == 0 ? "true" : "false", g_values[9] == 0 ? "true" : "false",
                 g_values[10] == 0 ? "true" : "false", g_values[11] == 0 ? "true" : "false",
                 g_values[12] == 0 ? "true" : "false", g_values[13] == 0 ? "true" : "false",
                 g_values[14] == 0 ? "true" : "false", g_values[15] == 0 ? "true" : "false",
                 g_values[16] == 0 ? "true" : "false", g_values[17] == 0 ? "true" : "false",
                 g_values[18] == 0 ? "true" : "false", g_values[19] == 0 ? "true" : "false");
    std::fclose(file);
    // Un autre programme (antivirus, launcher) peut tenir l'ancien fichier un court instant : sans nouvel essai, le réglage
    // serait perdu à la relecture.
    bool replaced = false;
    for (int attempt = 0; attempt < 10 && !replaced; ++attempt) {
        if (attempt > 0) Sleep(5);
        replaced = MoveFileExW(temporary.c_str(), g_store.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
        if (!replaced && GetLastError() != ERROR_ACCESS_DENIED && GetLastError() != ERROR_SHARING_VIOLATION) break;
    }
    if (!replaced) {
        diag::log("menu : impossible d'écrire les réglages (0x%08lX)", GetLastError());
    }
}

template <std::size_t row>
std::uint32_t row_get(const void* /*config*/) {
    if constexpr (row == kBenchRow) {
        g_bench_row_seen = true;
    }
    return g_values[row];
}

// Remplace la méthode « écrire » de NAMS, pour que rien ne soit ajouté à ses fichiers de réglages.
template <std::size_t row>
void row_set(const void* /*record*/, std::uint32_t value) {
    if (value >= kSettings[row].choices) {
        return;
    }
    if constexpr (row >= kBenchRow) {  // des boutons, pas des réglages : rien n'est enregistré
        if (row == kBenchRow && value == 0 && g_benchmark_action) {
            g_benchmark_action();
        }
        return;
    }
    g_values[row] = value;
    save_value();
    diag::log("menu : %s réglé sur le choix %u", kSettings[row].name, value);
}

const void* row_blocker(const void* /*record*/) {
    return nullptr;
}

bool row_available(const void* /*record*/) {
    return true;
}

void* build_page(RowList* out) {
    const auto build = reinterpret_cast<BuildRows>(g_base + kBuildRows);
    build(out, g_rows, g_rows + kPageRows);
    if (out->count == kPageRows) {
        // Les lignes d'origine restent les fiches de NAMS, comme l'échelle de rendu ajoutée à la fin.
        for (std::size_t i = 0; i < kOriginalRows; ++i) {
            out->items[i].row = g_base + kRows + i * kRowSize;
        }
        for (std::size_t i = 0; i < kOurRows; ++i) {
            out->items[kOriginalRows + i].vtable = g_vtable[i];
        }
        out->items[kPageRows - 1].row = g_base + kRenderScaleRow;
    }
    return out;
}

// Page ne contenant que nos lignes, pour les inscrire quand le menu est déjà construit.
void* build_ours(RowList* out) {
    const auto build = reinterpret_cast<BuildRows>(g_base + kBuildRows);
    build(out, g_rows + kOriginalRows, g_rows + kOriginalRows + kOurRows);
    if (out->count == kOurRows) {
        for (std::size_t i = 0; i < kOurRows; ++i) {
            out->items[i].vtable = g_vtable[i];
        }
    }
    return out;
}

std::uint8_t* relative_target(std::uint8_t* instruction, std::size_t length) {
    std::int32_t displacement = 0;
    std::memcpy(&displacement, instruction + length - 4, 4);
    return instruction + length + displacement;
}

bool matches(std::uint8_t* base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < kImageEnd) {
        return false;
    }
    std::uint8_t* page = base + kPageFunction;
    const std::uint8_t prologue[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x48, 0x8d, 0x15};
    if (std::memcmp(page, prologue, sizeof(prologue)) != 0 || relative_target(page + 8, 7) != base + kRows ||
        page[15] != 0x4c || page[16] != 0x8d || page[17] != 0x05 ||
        relative_target(page + 15, 7) != base + kRows + kOriginalRows * kRowSize || page[22] != 0xe8 ||
        relative_target(page + 22, 5) != base + kBuildRows) {
        return false;
    }
    const std::uint8_t build_prologue[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x38};
    const std::uint8_t register_prologue[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                              0x55, 0x53, 0x48, 0x81, 0xec, 0x98, 0x01, 0x00, 0x00};
    const std::uint8_t lea[] = {0x48, 0x8d, 0x15};
    const std::uint8_t mov[] = {0x41, 0xb8};
    std::uint32_t length = 0;
    std::memcpy(&length, base + kTextsLength + 2, 4);
    const auto* vtable = reinterpret_cast<const std::uintptr_t*>(base + kRowVtable);
    const char* first_row = nullptr;
    std::size_t first_length = 0;
    std::memcpy(&first_row, base + kRows + 0x10, 8);
    std::memcpy(&first_length, base + kRows + 0x18, 8);
    const char* scale_row = nullptr;
    std::memcpy(&scale_row, base + kRenderScaleRow + 0x10, 8);
    return std::memcmp(scale_row, "render_scale", 12) == 0 &&
           std::memcmp(base + kBuildRows, build_prologue, sizeof(build_prologue)) == 0 &&
           std::memcmp(base + kRegisterPage, register_prologue, sizeof(register_prologue)) == 0 &&
           std::memcmp(base + kTextsLea, lea, sizeof(lea)) == 0 &&
           relative_target(base + kTextsLea, 7) == base + kTexts &&
           std::memcmp(base + kTextsLength, mov, sizeof(mov)) == 0 && length == kTextsSize && vtable[1] == kRowSize &&
           vtable[2] == 8 && *reinterpret_cast<std::uint8_t**>(base + kPagePointer) == page && first_length == 4 &&
           std::memcmp(first_row, "fxaa", 4) == 0;
}

// Mémoire à moins de 2 Go de l'instruction qui la désigne.
char* allocate_near(std::uint8_t* base, std::size_t size) {
    for (std::uintptr_t step = 0x100000; step < 0x40000000; step += 0x100000) {
        auto* hint = reinterpret_cast<void*>((reinterpret_cast<std::uintptr_t>(base) & ~0xffffULL) - step);
        if (void* memory = VirtualAlloc(hint, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) {
            return static_cast<char*>(memory);
        }
    }
    return nullptr;
}

bool write(void* address, const void* data, std::size_t size, DWORD access) {
    DWORD protection = 0;
    if (!VirtualProtect(address, size, access, &protection)) {
        return false;
    }
    std::memcpy(address, data, size);
    VirtualProtect(address, size, protection, &protection);
    FlushInstructionCache(GetCurrentProcess(), address, size);
    return true;
}

bool add_texts(std::uint8_t* base) {
    std::string added;
    for (const Setting& setting : kSettings) {
        added += std::string("\n[") + setting.key + "]\n";
        for (const char* language : {"jp", "us", "fr", "it", "de", "es", "kr", "cn", "tw"}) {
            const bool french = std::strcmp(language, "fr") == 0;
            added += std::string("name.") + language + " = \"" + setting.name + "\"\n";
            added += std::string("help.") + language + " = \"" +
                     (french ? setting.help_french : setting.help_english) + "\"\n";
        }
        if (setting.labels != nullptr) {
            added += std::string("\n[") + setting.key + ".labels]\nall = " + setting.labels + "\n";
        }
    }
    const std::size_t total = kTextsSize + added.size();
    char* texts = allocate_near(base, total);
    if (texts == nullptr) {
        return false;
    }
    std::memcpy(texts, base + kTexts, kTextsSize);
    std::memcpy(texts + kTextsSize, added.data(), added.size());

    const std::intptr_t distance = reinterpret_cast<std::uint8_t*>(texts) - (base + kTextsLea + 7);
    if (distance < INT32_MIN || distance > INT32_MAX) {
        return false;
    }
    const auto displacement = static_cast<std::int32_t>(distance);
    const auto length = static_cast<std::uint32_t>(total);
    return write(base + kTextsLea + 3, &displacement, 4, PAGE_EXECUTE_READWRITE) &&
           write(base + kTextsLength + 2, &length, 4, PAGE_EXECUTE_READWRITE);
}

// Relit les libellés (désormais complétés) et remplace la table. L'ancienne reste allouée : NAMS peut
// encore pointer dedans.
bool reload_texts(std::uint8_t* base) {
    TextTable fresh{};
    reinterpret_cast<LoadTexts>(base + kLoadTexts)(&fresh);
    if (fresh.root == 0) {
        return false;
    }
    const auto find = reinterpret_cast<FindText>(base + kFindText);
    for (const Setting& setting : kSettings) {
        if (find(fresh.root, fresh.height, setting.key, std::strlen(setting.key)) == nullptr) {
            return false;
        }
    }
    return write(base + kTextsTable, &fresh, sizeof(fresh), PAGE_READWRITE);
}

}  // namespace

bool bench_row_seen() { return g_bench_row_seen.load(); }

void set_benchmark_action(void (*open)()) {
    g_benchmark_action = open;
}

void set_store(const std::wstring& path) {
    const std::lock_guard lock(g_store_mutex);
    g_store = path;
    g_stamp = {};
}

std::wstring store() {
    const std::lock_guard lock(g_store_mutex);
    return g_store;
}

void refresh() {
    const std::lock_guard lock(g_store_mutex);
    if (!g_store.empty()) {
        read_store();
    }
}

void refresh_cached() {
    const std::lock_guard lock(g_store_mutex);
    if (g_store.empty()) {
        return;
    }
    const FILETIME stamp = diag::file_watch::stamp(g_store);
    if ((stamp.dwLowDateTime == 0 && stamp.dwHighDateTime == 0) || CompareFileTime(&stamp, &g_stamp) == 0) {
        return;  // inchangé (ou pas encore vu) : aucun accès au disque
    }
    read_store();
}

bool install(std::uint8_t* base) {
    {
        const std::lock_guard lock(g_store_mutex);
        if (g_store.empty()) {
            g_store = default_store();
            diag::log("menu : réglages dans %ls", g_store.c_str());
        }
        g_stamp = {};
        read_store();
    }
    if (!matches(base)) {
        diag::log("menu : NAMS.exe non reconnu, aucun réglage ajouté au menu");
        return false;
    }
    // États « à faire » (3) ou « fait » (0) des libellés et de la ligne FXAA. En jeu, NAMS construit son
    // menu avant de charger les plugins : les deux sont alors faits.
    const std::uint32_t texts_state = *reinterpret_cast<const std::uint32_t*>(base + kTextsState);
    const std::uint32_t row_state = *reinterpret_cast<const std::uint32_t*>(base + kRows + 0x48);
    if ((texts_state != 3 && texts_state != 0) || (row_state != 3 && row_state != 0)) {
        diag::log("menu : menu en cours de construction, aucun réglage ajouté");
        return false;
    }
    const bool built = row_state == 0;
    g_base = base;

    // Nos fiches partent de celle de FXAA (un simple On/Off) : seuls le nom et la lecture changent.
    for (std::size_t i = 0; i < kOriginalRows; ++i) {
        std::memcpy(g_rows[i], base + kRows + i * kRowSize, kRowSize);
    }
    using Get = std::uint32_t (*)(const void*);
    using Set = void (*)(const void*, std::uint32_t);
    const Get gets[] = {&row_get<0>, &row_get<1>, &row_get<2>, &row_get<3>, &row_get<4>, &row_get<5>, &row_get<6>,
                                &row_get<7>, &row_get<8>, &row_get<9>, &row_get<10>, &row_get<11>, &row_get<12>,
                                &row_get<13>, &row_get<14>, &row_get<15>, &row_get<16>, &row_get<17>, &row_get<18>, &row_get<19>
#if NIER_FSR_BENCH
                                ,
                                &row_get<20>, &row_get<21>
#endif
    };
    static_assert(std::size(gets) == kOurRows);  // une ligne oubliée aurait une fonction nulle
    const Set sets[] = {&row_set<0>, &row_set<1>, &row_set<2>, &row_set<3>, &row_set<4>, &row_set<5>, &row_set<6>,
                                &row_set<7>, &row_set<8>, &row_set<9>, &row_set<10>, &row_set<11>, &row_set<12>,
                                &row_set<13>, &row_set<14>, &row_set<15>, &row_set<16>, &row_set<17>, &row_set<18>, &row_set<19>
#if NIER_FSR_BENCH
                                ,
                                &row_set<20>, &row_set<21>
#endif
    };
    static_assert(std::size(sets) == kOurRows);  // une ligne oubliée aurait une fonction nulle
    for (std::size_t i = 0; i < kOurRows; ++i) {
        std::uint8_t* ours = g_rows[kOriginalRows + i];
        std::memcpy(ours, base + kRows, kRowSize);
        const char* key = kSettings[i].key;
        const std::size_t key_length = std::strlen(key);
        std::memcpy(ours + 0x10, &key, 8);
        std::memcpy(ours + 0x18, &key_length, 8);
        std::memcpy(ours + 0x20, &gets[i], 8);
        if (kSettings[i].labels != nullptr) {
            const std::uint64_t list = 1;  // type « liste », suivi du nombre de choix
            const std::uint64_t choices = kSettings[i].choices;
            std::memcpy(ours + 0x00, &list, 8);
            std::memcpy(ours + 0x08, &choices, 8);
        }
        // Numéro de libellé encore à attribuer (état 3) : surtout pas celui de FXAA, copié avec sa fiche.
        const std::uint64_t no_text_id = 3;
        std::memcpy(ours + 0x48, &no_text_id, 8);

        std::memcpy(g_vtable[i], base + kRowVtable, sizeof(g_vtable[i]));
        g_vtable[i][7] = reinterpret_cast<const void*>(sets[i]);
        g_vtable[i][8] = reinterpret_cast<const void*>(&row_blocker);
        g_vtable[i][9] = reinterpret_cast<const void*>(&row_available);
    }

    // Place de la ligne partagée dans la liste construite ; son contenu vient ensuite de la fiche de NAMS.
    std::memcpy(g_rows[kPageRows - 1], base + kRenderScaleRow, kRowSize);

    const auto page = &build_page;
    if (!add_texts(base) || !write(base + kPagePointer, &page, sizeof(page), PAGE_READWRITE)) {
        diag::log("menu : écriture en mémoire impossible, réglage non ajouté");
        return false;
    }
    if (texts_state == 0 && !reload_texts(base)) {
        diag::log("menu : libellés non relus, réglage non ajouté");
        return false;
    }
    if (built) {
        const Page ours_only{&build_ours};
        Visited visited{0, 8, 0};
        reinterpret_cast<RegisterPage>(base + kRegisterPage)(&ours_only, &visited);
    }
    diag::log("menu : réglages ajoutés à la page Anticrénelage (FSR %s, FSR 4 %s, netteté %u/4, menu %s)",
              fsr_enabled() ? "On" : "Off", fsr4_enabled() ? "On" : "Off", g_values[2].load(),
              built ? "déjà construit" : "pas encore construit");
    return true;
}

bool fsr_enabled() {
    return g_values[0] == 0;
}

bool fsr4_enabled() {
    return g_values[1] == 0;
}

bool frame_generation_enabled() {
    return g_values[3] == 0;
}

int mode() {
    return static_cast<int>(g_values[4].load());
}

bool reactive_mask_wanted() {
    const std::uint32_t choice = g_values[5];
    return choice == 1 || (choice == 0 && g_values[1] != 0);  // Auto : actif avec FSR 3.1 seulement
}

bool memory_pool_enabled() {
    return g_values[7] == 0;
}

bool worker_sleep_enabled() {
    return g_values[8] == 0;
}

bool half_rate_shadows_enabled() {
    return g_values[9] == 0;
}

bool shadow_trim_enabled() {
    return g_values[10] == 0;
}

bool fast_frame_generation_enabled() {
    return g_values[11] == 0;
}

bool lean_meshes_enabled() {
    return g_values[12] == 0;
}

bool smooth_loading_enabled() {
    return g_values[13] == 0;
}

bool shadow_once_enabled() {
    return g_values[14] == 0;
}

bool empty_pads_enabled() {
    return g_values[15] == 0;
}

bool jump_control_enabled() {
    return g_values[16] == 0;
}

bool even_steps_enabled() {
    return g_values[17] == 0;
}

bool skip_repeats_enabled() {
    return g_values[18] == 0;
}

bool press_memory_enabled() {
    return g_values[19] == 0;
}

bool object_velocity_enabled() {
    return g_values[6] == 0;
}

bool object_velocity_needed() {
    return object_velocity_enabled() && (fsr_enabled() || frame_generation_enabled());
}

float sharpness() {
    return static_cast<float>(g_values[2]) / static_cast<float>(kSettings[2].choices - 1);
}

}  // namespace menu
