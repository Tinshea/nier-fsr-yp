#include <windows.h>

#include "diag/log.h"
#include "entry/nams_abi.h"

namespace {

// Statique : la table reste valide pendant toute la vie du processus.
nams::PluginTable g_table{};

}  // namespace

// Phase 0 : on s'annonce à NAMS, on écrit le journal, on ne touche à rien d'autre.
extern "C" __declspec(dllexport) const nams::PluginTable* nams_plugin_entry(const nams::HostHeader* host) {
    diag::open_log();
    diag::log("nier_fsr %s : nams_plugin_entry appelée (pid %lu)", NIER_FSR_VERSION, GetCurrentProcessId());

    if (host == nullptr) {
        diag::log("ERREUR : structure hôte absente, plugin désactivé");
        return nullptr;
    }
    // La taille est lue en premier : on ne lit le reste que si elle le permet.
    if (host->size < nams::kMinHostSize) {
        diag::log("ERREUR : structure hôte trop petite (0x%X), plugin désactivé", host->size);
        return nullptr;
    }
    diag::log("hôte : taille 0x%X, abi %u, sdk 0x%X", host->size, host->abi_version, host->sdk_version);
    if (host->abi_version != nams::kAbiVersion || host->sdk_version < nams::kSdkVersion) {
        diag::log("ERREUR : version de NAMS non prise en charge, plugin désactivé");
        return nullptr;
    }

    g_table.size = sizeof(g_table);
    g_table.abi_version = nams::kAbiVersion;
    g_table.sdk_version = nams::kSdkVersion;
    g_table.name = "nier_fsr";
    g_table.version = NIER_FSR_VERSION;
    g_table.requested_threads = nams::kRequestedThreads;
    diag::log("table du plugin renvoyée à NAMS (phase 0 : aucun hook installé)");
    return &g_table;
}
