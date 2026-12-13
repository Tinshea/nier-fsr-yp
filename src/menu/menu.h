// Ajoute nos réglages « FSR », « FSR 4 » et netteté (plus l'échelle de rendu de NAMS) dans le menu de NAMS (Écran (NAMS) > Anticrénelage).
// Tout se fait en mémoire : aucun fichier de NAMS n'est modifié.
#pragma once

#include <cstdint>
#include <string>

namespace menu {

// `base` est l'adresse où NAMS.exe est chargé. À appeler avant que NAMS ne construise son menu.
// Renvoie false, sans rien modifier, si cette version de NAMS n'est pas exactement celle attendue.
bool install(std::uint8_t* base);

// Lignes « Benchmark » et « Benchmark Results » (module de benchmark seulement), des boutons : l'appui est lu par
// bench/menu_press.h. `open` n'est qu'un repli, appelé si la liste de la ligne Benchmark est validée.
void set_benchmark_action(void (*open)());
// Sa place dans la page et le nombre de lignes de la page, et si NAMS a déjà lu la ligne (page affichée).
constexpr std::uint32_t kBenchRowIndex = 24, kResultsRowIndex = 25, kBenchPageRows = 27;
bool bench_row_seen();

// Valeurs des réglages, enregistrées dans <jeu>\nams\_internal\nier_fsr.json, que le launcher YP modifie aussi.
void refresh();                           // relit le fichier s'il a changé
void refresh_cached();  // même chose depuis le thread de Present : seulement si diag::file_watch l'a vu changer
void set_store(const std::wstring& path);  // autre fichier (tests) ; avant refresh() ou install()
std::wstring store();                      // chemin du fichier de réglages (vide avant install())
bool fsr_enabled();
bool fsr4_enabled();  // version 4 plutôt que 3.1
float sharpness();    // 0 à 1
bool frame_generation_enabled();  // Off par défaut
// Mode de résolution de rendu (P2) : 0 Off (échelle de rendu de NAMS), 1 Native AA, 2 Quality, 3 Balanced,
// 4 Performance, 5 Ultra Performance. Lu au lancement du jeu.
int mode();
// Masque réactif (P3) : choix Auto / On / Off ; Auto = actif avec FSR 3.1, coupé avec FSR 4. Lu au lancement du jeu.
bool reactive_mask_wanted();
// Vitesse des objets du jeu envoyée à FSR (P4). Demande l'option Blur du jeu ; lu au lancement du jeu.
bool object_velocity_enabled();
// La même, seulement si elle sert : avec FSR ou la génération d'images. Sinon le plugin ne force pas Blur dans le jeu,
// dont il ne pourrait plus retirer le flou.
bool object_velocity_needed();
// Réserve de mémoire graphique (hooks/memory_pool.h). On par défaut ; vaut pour les créations suivantes.
bool memory_pool_enabled();
// Mise en veille des ouvriers de NAMS sans travail (hooks/spin_fix.h). On par défaut ; s'applique aussitôt.
bool worker_sleep_enabled();
// Ombres lointaines à tour de rôle (fsr/shadow_cache.h). On par défaut ; s'applique aussitôt, avec FSR ou la génération d'images.
bool half_rate_shadows_enabled();
// Tri des ombres (fsr/shadow_trim.h). On par défaut ; coupé aussitôt, mais remis au lancement suivant si le jeu a démarré
// sans. Avec FSR ou la génération d'images seulement.
bool shadow_trim_enabled();
// Génération d'images sans FSR préparée 1,5 fois plus petit par côté (fsr/control.cpp). On par défaut ; s'applique aussitôt.
bool fast_frame_generation_enabled();
// Modèles allégés (fsr/shadow_trim.h). On par défaut ; s'applique aussitôt, seulement si le tri des ombres est actif.
bool lean_meshes_enabled();
// Chargement de la carte sans effacement inutile (hooks/load_clear.h). On par défaut ; s'applique aussitôt.
bool smooth_loading_enabled();
// Ombres écrites une seule fois (fsr/shadow_once.h). On par défaut ; s'applique aussitôt.
bool shadow_once_enabled();
// Emplacements de manette vides demandés une fois par seconde (hooks/pad_poll.h). Off par défaut ; s'applique aussitôt.
bool empty_pads_enabled();
// Contrôle des sauts comme à 60 FPS, et pas de mouvement réguliers (hooks/time_step.h). Off par défaut ; s'appliquent aussitôt.
bool jump_control_enabled();
bool even_steps_enabled();
// Commandes répétées non envoyées à NAMS (hooks/state_filter.h). Off par défaut ; s'applique aussitôt.
bool skip_repeats_enabled();
// Appuis gardés en mémoire aussi longtemps qu'à 60 FPS (hooks/time_step.h). Off par défaut ; s'applique aussitôt.
bool press_memory_enabled();

}  // namespace menu
