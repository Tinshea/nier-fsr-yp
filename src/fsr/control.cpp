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

std::atomic<bool> g_active{false};
std::atomic<unsigned> g_dispatches{0};
std::atomic<bool> g_reset{true};
std::atomic<long long> g_last_time{0};
std::atomic<bool> g_prepared{false};
std::atomic<unsigned> g_prepasses{0};
std::atomic<unsigned> g_blooms{0};
std::atomic<unsigned> g_captures{0};
std::atomic<unsigned> g_velocity_runs{0};
diag::Flag g_p4{L"nier_fsr_p4.flag"};
diag::Flag g_p4_pause{L"nier_fsr_p4_pause.flag"};  // pour comparer avec et sans dans un même lancement  // P4 : vitesse des objets du jeu envoyée à FSR (lue au lancement du jeu)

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
    region::end(list);
    camera::Motion motion;
    if (!camera::recording_motion(motion)) {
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
    if (t_scene.velocity != nullptr && (g_p4.read() || menu::object_velocity_enabled()) && !g_p4_pause.read()) {
        sized_inputs.velocity = t_scene.velocity;
        sized_inputs.velocity_state = t_scene.velocity_state;
        ++g_velocity_runs;
    }
    if (region::enabled()) {
        const D3D12_RESOURCE_DESC scene = t_scene.color->GetDesc();
        region::render_size(static_cast<UINT>(scene.Width), scene.Height, sized_inputs.render_width,
                            sized_inputs.render_height);
    }
    bool recorded;
    {
        const list_state::Ours ours;
        recorded = fsr::dispatch(sized_inputs);
    }
    if (recorded) {
        list_state::restore(list, list_state::original_calls(list));
        ++g_dispatches;
    }
}

}  // namespace

void on_reset(const void* list) {
    if (t_scene.list == list) {
        t_scene = Scene{};
    }
}

void on_prepass(const void* list, const void* depth) {
    ++g_prepasses;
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
    if (t_scene.list != list || t_scene.color == nullptr || t_scene.captured ||
        !(transparents::enabled() || menu::reactive_mask_wanted()) ||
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

void on_targets(ID3D12GraphicsCommandList* list, const D3D12_RESOURCE_DESC& target, bool has_depth) {
    if (t_scene.list != list || t_scene.color == nullptr || has_depth ||
        !g_active.load(std::memory_order_relaxed)) {
        return;
    }
    // Début du bloom : première cible HDR plus petite que la scène (1920x1080 pour une scène 2560x1440).
    if (target.Format != DXGI_FORMAT_R11G11B10_FLOAT || target.Width >= t_scene.color->GetDesc().Width) {
        return;
    }
    run(list);
    t_scene = Scene{};
}

void on_present(ID3D12CommandQueue* queue) {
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
        if (g_p4.read() || menu::object_velocity_enabled()) {
            diag::log("P4 : sur 1500 images, vitesse des objets du jeu envoyée à FSR %u fois", g_velocity_runs.exchange(0));
        }
        if (transparents::enabled() || menu::reactive_mask_wanted()) {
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
        menu::refresh();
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
    }
    // Sans FSR, le jitter ferait trembler l'image : il ne s'active que si FSR vient réellement de tourner.
    // Diagnostic : le fichier nier_fsr_nojitter.flag coupe le jitter tant qu'il existe.
    static bool still = false;
    static unsigned polls = 0;
    if (polls++ % 30 == 0) {
        const bool found = GetFileAttributesW((diag::directory() + L"nier_fsr_nojitter.flag").c_str()) !=
                           INVALID_FILE_ATTRIBUTES;
        if (found != still) {
            still = found;
            diag::log("jitter : %s", still ? "coupé pour diagnostic" : "rétabli");
        }
    }
    jitter::set_enabled(active && ran && !still);
    framegen::set_enabled(menu::frame_generation_enabled() && active && ran);
}

}  // namespace fsr_control
