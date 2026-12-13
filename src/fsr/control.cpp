#include "fsr/control.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <string>

#include "camera/camera.h"
#include "diag/log.h"
#include "fsr/framegen.h"
#include "fsr/jitter.h"
#include "fsr/list_hooks.h"
#include "fsr/region.h"
#include "fsr/transparents.h"
#include "fsr/upscaler.h"
#include "fsr/mip_bias.h"
#include "menu/menu.h"

namespace fsr_control {
namespace {

struct Scene {
    const void* list = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* color = nullptr;  // texture de la dernière passe de géométrie
    D3D12_RESOURCE_STATES color_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    bool on_scene_target = false;  // la cible courante est la scène, avec la profondeur de la scène
    bool copy_seen = false;        // P3 : la copie de la scène a été dessinée
    bool captured = false;         // P3 : la scène a été copiée au début des transparents
    ID3D12Resource* velocity = nullptr;  // P4 : cible de vitesse des objets du jeu, de cette image
    D3D12_RESOURCE_STATES velocity_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
};

// La scène d'une image est enregistrée par un seul thread, dans une seule command list.
thread_local Scene t_scene;

// P5 : image sans interface (voir notes/p5.md). L'interface du jeu se dessine avec mélange dans une cible HDR
// pleine taille qui n'a pas encore servi dans l'image, après le lancement de FSR ; la cible est copiée juste
// avant son premier dessin. Sans interface dans une image, la cible apprise est copiée au premier dessin qui
// suit le branchement de la swap chain.
struct Hud {
    const void* list = nullptr;
    bool armed = false;     // FSR a tourné dans cette image et la génération attend une copie
    bool captured = false;
    UINT64 width = 0;       // taille de la scène (donc d'affichage)
    UINT height = 0;
    ID3D12Resource* current = nullptr;  // cible HDR pleine taille branchée sans profondeur, sinon nul
    const void* bound[32] = {};         // cibles HDR pleines déjà branchées dans cette image
    unsigned bound_count = 0;
    const void* fresh[8] = {};          // celles branchées pour la première fois après le lancement de FSR
    unsigned fresh_count = 0;
    bool backbuffer = false;            // la cible courante est une image de la swap chain
    D3D12_RESOURCE_STATES final_state = D3D12_RESOURCE_STATE_COMMON;
    bool final_known = false;           // l'état de l'image finale est connu dans cette image
};
thread_local Hud t_hud;
std::atomic<ID3D12Resource*> g_final{nullptr};  // image finale avant l'interface, apprise à la première copie
std::atomic<unsigned> g_hud_first{0};
std::atomic<unsigned> g_hud_spare{0};

// Mêmes proportions à 2 % près (une cible arrondie au pixel, 1920x1080 contre 2560x1440).
bool same_proportions(UINT64 width, UINT height, UINT64 other_width, UINT other_height) {
    if (height == 0 || other_height == 0) return false;
    const double a = static_cast<double>(width) / height;
    const double b = static_cast<double>(other_width) / other_height;
    return a > b * 0.98 && a < b * 1.02;
}

bool contains(const void* const* items, unsigned count, const void* item) {
    for (unsigned i = 0; i < count; ++i) {
        if (items[i] == item) {
            return true;
        }
    }
    return false;
}

std::atomic<bool> g_active{false};   // FSR
std::atomic<bool> g_working{false};  // FSR, ou génération d'images sans FSR
bool g_alone = false;  // génération d'images seule ; thread de Present
std::atomic<unsigned> g_dispatches{0};
std::atomic<bool> g_reset{true};
std::atomic<long long> g_last_time{0};
std::atomic<bool> g_prepared{false};
std::atomic<unsigned> g_prepasses{0};
std::atomic<unsigned> g_blooms{0};
std::atomic<unsigned long long> g_prepass_total{0};  // jamais remis à zéro (benchmark)
std::atomic<unsigned long long> g_bloom_total{0};
std::atomic<unsigned> g_captures{0};
std::atomic<unsigned> g_velocity_runs{0};
std::atomic<unsigned> g_blind{0};  // lancements sans la caméra de l'image (filet de sécurité)
// P4 : tant que ce fichier existe, la vitesse des objets n'est plus envoyée à FSR (comparaison dans un même lancement).
diag::Flag g_p4_pause{L"nier_fsr_p4_pause.flag"};
// Génération d'images sans FSR : profondeur et mouvements préparés à la taille de FSR Qualité (1,5 fois plus petits par
// côté) au lieu de la taille de l'écran. Essai (notes/bench/b4.md, « Frame generation prepared at a smaller size »).
diag::Flag g_coarse{L"nier_fsr_fgcoarse.flag"};

ID3D12Resource* resource(const void* pointer) {
    return static_cast<ID3D12Resource*>(const_cast<void*>(pointer));
}

// Millisecondes depuis le lancement précédent, bornées (chargements, pauses).
float elapsed_ms() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const long long before = g_last_time.exchange(now.QuadPart);
    const float ms = static_cast<float>(1000.0 * static_cast<double>(now.QuadPart - before) /
                                        static_cast<double>(frequency.QuadPart));
    return before == 0 || ms > 100 ? 16.7f : (ms < 1 ? 1 : ms);
}

void run(ID3D12GraphicsCommandList* list) {
    ++g_blooms;
    ++g_bloom_total;
    region::end(list);
    // La zone réduite doit toujours être agrandie, sinon l'écran n'en montre que le coin. Certaines scènes (Ruines
    // après un saut de phase) ne lient pas la caméra pendant la pré-passe : on lance alors FSR avec la dernière
    // caméra connue, déclarée discontinue (FSR repart de zéro, aucune image générée).
    static camera::Motion s_known{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, 0.1f, 10000.0f, 0.9f,
                                  {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, false};
    camera::Motion motion;
    if (camera::recording_motion(motion)) {
        s_known = motion;
    } else if (region::enabled()) {
        motion = s_known;
        motion.continuous = false;
        ++g_blind;
    } else {
        return;
    }
    // Trajet : position et direction de la caméra, une ligne par seconde, pour relire où le joueur est passé.
    static ULONGLONG s_path = 0;
    if (const ULONGLONG tick = GetTickCount64(); tick - s_path >= 1000) {
        s_path = tick;
        diag::log("trajet : caméra %.1f %.1f %.1f, regarde %.2f %.2f %.2f", motion.position[0], motion.position[1],
                  motion.position[2], motion.forward[0], motion.forward[1], motion.forward[2]);
    }
    const jitter::Offset offset = jitter::current(list);
    const fsr::Inputs inputs{list,
                             t_scene.color,
                             t_scene.color_state,
                             t_scene.depth,
                             D3D12_RESOURCE_STATE_DEPTH_WRITE,
                             offset.x,
                             offset.y,
                             motion,
                             elapsed_ms(),
                             g_reset.exchange(false)};
    fsr::Inputs sized_inputs = inputs;
    if (t_scene.velocity != nullptr && menu::object_velocity_enabled() && !g_p4_pause.read()) {
        sized_inputs.velocity = t_scene.velocity;
        sized_inputs.velocity_state = t_scene.velocity_state;
        ++g_velocity_runs;
    }
    if (region::enabled()) {
        const D3D12_RESOURCE_DESC scene = t_scene.color->GetDesc();
        region::render_size(static_cast<UINT>(scene.Width), scene.Height, sized_inputs.render_width,
                            sized_inputs.render_height);
    }
    static float s_coarse = 1;
    sized_inputs.coarse = !g_active.load() && g_coarse.read() ? 1.5f : 1.0f;
    if (sized_inputs.coarse != s_coarse) {
        s_coarse = sized_inputs.coarse;
        sized_inputs.reset = true;  // les images gardées par la génération ont l'autre taille
        diag::log("génération d'images : préparation %s", s_coarse > 1 ? "réduite (1,5 par côté)" : "en entier");
    }
    bool recorded;
    {
        const list_state::Ours ours;
        recorded = g_active.load() ? fsr::dispatch(sized_inputs) : fsr::prepare_only(sized_inputs);
    }
    if (recorded) {
        list_state::restore(list, list_state::original_calls(list));
        ++g_dispatches;
        if (t_hud.list == list && framegen::hudless_wanted()) {
            t_hud.armed = true;
            t_hud.captured = false;
        }
    }
}

}  // namespace

void on_reset(const void* list) {
    if (t_scene.list == list) {
        t_scene = Scene{};
    }
    if (t_hud.list == list) {
        t_hud = Hud{};
    }
}

void on_prepass(const void* list, const void* depth) {
    ++g_prepasses;
    ++g_prepass_total;
    t_hud = Hud{};
    t_hud.list = list;
    t_scene = Scene{};
    t_scene.list = list;
    t_scene.depth = resource(depth);
    fsr::discard_opaque();
}

void on_scene(const void* list, const void* color) {
    if (t_scene.list == list) {
        t_scene.color = resource(color);
        t_scene.color_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        t_scene.on_scene_target = true;
        if (t_hud.list == list && color != nullptr) {
            const D3D12_RESOURCE_DESC desc = resource(color)->GetDesc();
            t_hud.width = desc.Width;
            t_hud.height = desc.Height;
        }
    }
}

void on_velocity(const void* list, const void* target) {
    if (t_scene.list == list) {
        t_scene.velocity = resource(target);
        t_scene.velocity_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
}

void on_other_target(const void* list) {
    if (t_scene.list == list) {
        t_scene.on_scene_target = false;
    }
}

void on_draw(ID3D12GraphicsCommandList* list, const ID3D12PipelineState* pipeline) {
    if (t_hud.list == list && t_hud.armed && !t_hud.captured) {
        ID3D12Resource* source = nullptr;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        bool first = false;
        if (t_hud.current != nullptr && contains(t_hud.fresh, t_hud.fresh_count, t_hud.current) &&
            transparents::kind(pipeline) == transparents::Kind::Blend) {
            source = t_hud.current;  // premier mélange dans une cible neuve : début de l'interface
            first = true;
        } else if (t_hud.backbuffer && g_final.load() != nullptr && t_hud.final_known) {
            source = g_final.load();  // pas d'interface dans cette image : l'image finale telle quelle
            state = t_hud.final_state;
        }
        if (source != nullptr) {
            t_hud.captured = true;
            if (framegen::capture_hudless(list, source, state)) {
                if (first) {
                    g_final = source;
                    ++g_hud_first;
                } else {
                    ++g_hud_spare;
                }
            }
        }
    }
    if (t_scene.list != list || t_scene.color == nullptr || t_scene.captured ||
        !menu::reactive_mask_wanted() ||
        !g_active.load(std::memory_order_relaxed) || transparents::paused()) {
        return;
    }
    switch (transparents::kind(pipeline)) {
        case transparents::Kind::SceneCopy:
            t_scene.copy_seen = true;
            break;
        case transparents::Kind::Blend:
            // Premier mélange sur la scène après la copie de la scène : début des transparents.
            if (t_scene.copy_seen && t_scene.on_scene_target) {
                t_scene.captured = true;
                UINT width = static_cast<UINT>(t_scene.color->GetDesc().Width);
                UINT height = t_scene.color->GetDesc().Height;
                if (region::enabled()) {
                    region::render_size(width, height, width, height);
                }
                if (fsr::capture_opaque(list, t_scene.color, width, height)) {
                    ++g_captures;
                }
            }
            break;
        case transparents::Kind::None:
            break;
    }
}

void on_barriers(const void* list, UINT count, const D3D12_RESOURCE_BARRIER* barriers) {
    if (t_hud.list == list && barriers != nullptr && g_final.load() != nullptr) {
        for (UINT i = 0; i < count; ++i) {
            if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[i].Transition.pResource == g_final.load()) {
                t_hud.final_state = barriers[i].Transition.StateAfter;
                t_hud.final_known = true;
            }
        }
    }
    if (t_scene.list != list || t_scene.color == nullptr || barriers == nullptr) {
        return;
    }
    for (UINT i = 0; i < count; ++i) {
        if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && t_scene.velocity != nullptr &&
            barriers[i].Transition.pResource == t_scene.velocity) {
            t_scene.velocity_state = barriers[i].Transition.StateAfter;
        }
        if (barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
            barriers[i].Transition.pResource == t_scene.color) {
            t_scene.color_state = barriers[i].Transition.StateAfter;
        }
    }
}

void on_targets(ID3D12GraphicsCommandList* list, const D3D12_RESOURCE_DESC& target, bool has_depth,
                const void* target_resource, bool backbuffer) {
    if (t_hud.list == list) {
        t_hud.backbuffer = backbuffer && !has_depth;
        t_hud.current = nullptr;
        if (!has_depth && target_resource != nullptr && t_hud.width != 0 && target.Format == DXGI_FORMAT_R11G11B10_FLOAT &&
            target.Width == t_hud.width && target.Height == t_hud.height) {
            t_hud.current = resource(target_resource);
            if (!contains(t_hud.bound, t_hud.bound_count, target_resource) && t_hud.bound_count < 32) {
                t_hud.bound[t_hud.bound_count++] = target_resource;
                if (t_hud.armed && t_hud.fresh_count < 8) {
                    t_hud.fresh[t_hud.fresh_count++] = target_resource;
                }
            }
        }
    }
    if (t_scene.list != list || t_scene.color == nullptr || has_depth ||
        !g_working.load(std::memory_order_relaxed)) {
        return;
    }
    // Début du bloom : première cible HDR plus petite que la scène, aux proportions de l'écran (1920x1080 pour une
    // scène 2560x1440). Le brouillard local de la Ville inondée dessine avant les transparents dans une cible
    // R11G11B10F carrée de 512x512 : elle ne doit pas lancer FSR (sinon brume et transparents passent après FSR, en
    // pleine taille sur la profondeur réduite : rectangle net de la zone de rendu, b4_s34).
    const D3D12_RESOURCE_DESC scene = t_scene.color->GetDesc();
    if (target.Format != DXGI_FORMAT_R11G11B10_FLOAT || target.Width >= scene.Width ||
        !same_proportions(target.Width, target.Height, scene.Width, scene.Height)) {
        return;
    }
    run(list);
    t_scene = Scene{};
}

void request_reset() { g_reset = true; }

bool needed() {
    return !fsr::failed() &&
           (menu::fsr_enabled() || (menu::frame_generation_enabled() && framegen::has_swap_chain()));
}

void on_present(ID3D12CommandQueue* queue) {
    framegen::submit_hudless(queue);
    if (!g_prepared.exchange(true)) {
        const std::wstring library = diag::directory() + L"nier_fsr_ffx\\amd_fidelityfx_dx12.dll";
        if (GetFileAttributesW(library.c_str()) == INVALID_FILE_ATTRIBUTES) {
            diag::log("FSR indisponible : nier_fsr_ffx\\amd_fidelityfx_dx12.dll absent (relancer install.ps1)");
        } else {
            fsr::set_library(library);
            fsr::set_prepared_callback(&framegen::prepare);
        }
        UINT64 frequency = 0;
        if (queue && SUCCEEDED(queue->GetTimestampFrequency(&frequency))) {
            fsr::set_timestamp_frequency(frequency);
        }
    }
    // Image sans lancement (menu, chargement, scène non reconnue) : les images accumulées ne valent plus rien.
    static unsigned last = 0;
    const unsigned dispatches = g_dispatches.load();
    const bool ran = dispatches != last;
    if (!ran) {
        g_reset = true;
    }
    last = dispatches;

    // Pour savoir, après coup, à quelle étape FSR s'est arrêté.
    static unsigned presents = 0;
    static unsigned launched = 0;
    launched += ran ? 1 : 0;
    if (++presents == 1500) {
        diag::log("FSR : sur %u images, pré-passe vue %u fois, bloom reconnu %u fois, lancé %u fois", presents,
                  g_prepasses.exchange(0), g_blooms.exchange(0), launched);
        presents = launched = 0;
        if (const unsigned blind = g_blind.exchange(0)) {
            diag::log("FSR : %u lancements sans la caméra de l'image (agrandissement seul, sans cumul)", blind);
        }
        if (menu::object_velocity_enabled()) {
            diag::log("P4 : sur 1500 images, vitesse des objets du jeu envoyée à FSR %u fois", g_velocity_runs.exchange(0));
        }
        if (framegen::hudless_wanted()) {
            diag::log("P5 : sur 1500 images, image sans interface copiée au premier dessin de l'interface %u fois, "
                      "au branchement de la swap chain %u fois, transmise à FidelityFX %u fois",
                      g_hud_first.exchange(0), g_hud_spare.exchange(0), framegen::take_hudless_passed());
        }
        if (menu::reactive_mask_wanted()) {
            diag::log("P3 : sur 1500 images, scène copiée au début des transparents %u fois, masque réactif généré "
                      "%u fois", g_captures.exchange(0), fsr::take_reactive_count());
        }
        const unsigned generated = framegen::take_generated();
        if (generated) {
            diag::log("génération d'images : %u images intercalées sur les 1500 dernières (%u attentes)", generated,
                      framegen::take_waits());
        }
        const mip_bias::Counts textures = mip_bias::counts();
        if (textures.samplers || textures.static_samplers) {
            diag::log("textures : %u samplers et %u samplers fixes plus nets", textures.samplers,
                      textures.static_samplers);
        }
    }

    // Plus l'agrandissement est fort, plus le cycle de jitter est long.
    unsigned phases = jitter::kPhases;
    if (region::enabled()) {
        phases = static_cast<unsigned>(jitter::kPhases * region::ratio() * region::ratio());
    }
    jitter::set_phases(phases);
    jitter::next_frame();

    // Un réglage changé depuis le launcher YP s'applique en cours de partie.
    static unsigned frames = 0;
    if (frames++ % 60 == 0) {
        menu::refresh_cached();
    }
    fsr::set_sharpness(menu::sharpness());

    // Changement de version : nouveau contexte, sans images accumulées.
    static int version = 0;
    const int wanted = menu::fsr4_enabled() ? 4 : 3;
    if (wanted != version) {
        version = wanted;
        fsr::set_version(version);
        g_reset = true;
    }

    const bool active = menu::fsr_enabled() && !fsr::failed();
    if (active != g_active.exchange(active)) {
        diag::log("FSR : %s", active ? "activé" : "coupé");
        g_reset = true;
    }
    const bool working = needed();
    if (working != g_working.exchange(working) || (working && !active) != g_alone) {
        g_alone = working && !active;
        if (g_alone) diag::log("génération d'images sans FSR : image du jeu en pleine résolution, sans décalage");
    }
    // Sans FSR, le jitter ferait trembler l'image : il ne s'active que si FSR vient réellement de tourner.
    jitter::set_enabled(active && ran);
    framegen::set_enabled(menu::frame_generation_enabled() && working && ran);
}

Totals totals() {
    return {g_prepass_total.load(), g_bloom_total.load(), g_dispatches.load()};
}

}  // namespace fsr_control
