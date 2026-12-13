cmake_minimum_required(VERSION 3.25)
project(nier_fsr VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "nier_fsr ne se compile qu'en x64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Runtime C++ statique : aucune DLL supplémentaire à installer.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/W4 /utf-8 /permissive-)

add_library(nier_fsr SHARED
    src/entry/plugin.cpp
    src/diag/log.cpp src/diag/file_watch.cpp src/diag/hook_cost.cpp
    src/diag/bench.cpp
    src/fsr/blur_force.cpp
    src/hooks/patch.cpp
    src/hooks/d3d12_hooks.cpp src/hooks/memory_pool.cpp src/hooks/spin_fix.cpp
    src/hooks/load_clear.cpp src/hooks/pad_poll.cpp src/hooks/time_step.cpp src/hooks/state_filter.cpp
    src/hooks/slots_check.cpp
    src/capture/frame_graph.cpp
    src/capture/shader_patch.cpp
    src/capture/dump.cpp
    src/capture/constants.cpp
    src/capture/shaders.cpp
    src/capture/inventory.cpp
    src/capture/passtime.cpp src/capture/pass_cost.cpp src/capture/pass_swap.cpp
    src/capture/shadow_census.cpp src/capture/hidden_census.cpp
    src/camera/camera.cpp
    src/view/debug_view.cpp
    src/menu/menu.cpp
    src/fsr/jitter.cpp
    src/fsr/region.cpp
    src/fsr/compute_region.cpp
    src/fsr/shadow_trim.cpp
    src/fsr/hidden_skip.cpp
    src/fsr/shadow_once.cpp
    src/fsr/shadow_cache.cpp
    src/fsr/list_state.cpp
    src/fsr/list_hooks.cpp
    src/fsr/upscaler.cpp
    src/fsr/transparents.cpp
    src/fsr/control.cpp
    src/present/proxy.cpp
    src/fsr/mip_bias.cpp
    src/fsr/hudless.cpp
    src/fsr/framegen.cpp)
# En-têtes FidelityFX (tools/fetch_ffx.py). La DLL est chargée à l'exécution.
set(FFX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffx-1.1.4")
if(NOT EXISTS "${FFX_DIR}/ffx-api/include/ffx_api/ffx_api.h")
    message(FATAL_ERROR "FidelityFX absent : python -I tools/fetch_ffx.py")
endif()
target_include_directories(nier_fsr SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
target_link_libraries(nier_fsr PRIVATE d3dcompiler d3d12 shell32 ole32)
target_include_directories(nier_fsr PRIVATE src)
target_compile_definitions(nier_fsr PRIVATE NIER_FSR_VERSION="${PROJECT_VERSION}")
# Les interceptions appellent beaucoup de petites fonctions d'autres fichiers, des milliers de fois par image.
set_target_properties(nier_fsr PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

# Test hors jeu : charge la DLL et appelle son entrée comme le ferait NAMS.
enable_testing()
add_executable(entry_test tests/entry_test.cpp)
target_include_directories(entry_test PRIVATE src)
add_test(NAME entry COMMAND entry_test $<TARGET_FILE:nier_fsr>)

add_executable(hooks_test tests/hooks_test.cpp)
target_include_directories(hooks_test PRIVATE src)
target_link_libraries(hooks_test PRIVATE d3d12 dxgi user32)
add_test(NAME hooks COMMAND hooks_test $<TARGET_FILE:nier_fsr>)
# Les deux tests écrivent le même journal.
set_tests_properties(entry hooks PROPERTIES RESOURCE_LOCK log)
# Coût des interceptions, à lancer à la main avec des shaders relevés : pas un test.
add_executable(hook_bench tests/hook_bench.cpp)
target_include_directories(hook_bench PRIVATE src)
target_link_libraries(hook_bench PRIVATE d3d12 dxgi user32)

add_executable(constants_test tests/constants_test.cpp src/capture/constants.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(constants_test PRIVATE src)
add_test(NAME constants COMMAND constants_test)
set_tests_properties(constants PROPERTIES RESOURCE_LOCK log)

add_executable(camera_test tests/camera_test.cpp src/camera/camera.cpp)
target_include_directories(camera_test PRIVATE src)
add_test(NAME camera COMMAND camera_test)

add_executable(view_test tests/view_test.cpp src/view/debug_view.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(view_test PRIVATE src)
target_link_libraries(view_test PRIVATE d3d12 dxgi d3dcompiler user32)
add_test(NAME view COMMAND view_test)
set_tests_properties(view PROPERTIES RESOURCE_LOCK log)

# Avec -DNAMS_EXE=<chemin>, le test vérifie aussi la pose du réglage sur le vrai programme (non exécuté).
set(NAMS_EXE "" CACHE FILEPATH "NAMS.exe, pour le test du menu")
add_executable(menu_test tests/menu_test.cpp src/menu/menu.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(menu_test PRIVATE src)
target_link_libraries(menu_test PRIVATE shell32)
# La ligne « Benchmark » est testée avec les autres.
target_compile_definitions(menu_test PRIVATE NIER_FSR_BENCH=1)
add_test(NAME menu COMMAND menu_test ${NAMS_EXE})
set_tests_properties(menu PROPERTIES RESOURCE_LOCK log)

add_executable(list_state_test tests/list_state_test.cpp src/fsr/list_state.cpp)
target_include_directories(list_state_test PRIVATE src)
add_test(NAME list_state COMMAND list_state_test)

# FSR réel sur la carte graphique, hors jeu.
add_executable(upscaler_test tests/upscaler_test.cpp src/fsr/upscaler.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(upscaler_test PRIVATE src)
target_include_directories(upscaler_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
target_link_libraries(upscaler_test PRIVATE d3d12 dxgi d3dcompiler)
# Préparation seule (génération d'images sans FSR), en entier et réduite, sur la carte logicielle.
add_executable(prepare_test tests/prepare_test.cpp src/fsr/upscaler.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(prepare_test PRIVATE src)
target_include_directories(prepare_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
target_link_libraries(prepare_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME prepare COMMAND prepare_test "${FFX_DIR}/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll")
set_tests_properties(prepare PROPERTIES RESOURCE_LOCK log)

add_test(NAME upscaler COMMAND upscaler_test "${FFX_DIR}/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll")
set_tests_properties(upscaler PROPERTIES RESOURCE_LOCK log)

add_executable(framegen_test tests/framegen_test.cpp src/fsr/framegen.cpp src/fsr/hudless.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(framegen_test PRIVATE src)
target_include_directories(framegen_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
target_link_libraries(framegen_test PRIVATE d3d12 dxgi d3dcompiler user32)
add_test(NAME framegen COMMAND framegen_test "${FFX_DIR}/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll")
set_tests_properties(framegen PROPERTIES RESOURCE_LOCK log)

add_executable(proxy_test tests/proxy_test.cpp src/present/proxy.cpp src/fsr/list_state.cpp
               src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(proxy_test PRIVATE src)
target_include_directories(proxy_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
target_link_libraries(proxy_test PRIVATE d3d12 dxgi d3dcompiler user32)
add_test(NAME proxy COMMAND proxy_test "${FFX_DIR}/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll")
set_tests_properties(proxy PROPERTIES RESOURCE_LOCK log)

add_executable(mip_test tests/mip_test.cpp src/fsr/mip_bias.cpp src/hooks/patch.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(mip_test PRIVATE src)
target_link_libraries(mip_test PRIVATE d3d12)
add_test(NAME mip COMMAND mip_test)
set_tests_properties(mip PROPERTIES RESOURCE_LOCK log)

add_executable(shadow_schedule_test tests/shadow_schedule_test.cpp)
target_include_directories(shadow_schedule_test PRIVATE src)
add_test(NAME shadow_schedule COMMAND shadow_schedule_test)

add_executable(inventory_test tests/inventory_test.cpp src/capture/inventory.cpp src/capture/constants.cpp
               src/fsr/list_state.cpp src/fsr/compute_region.cpp src/fsr/region.cpp src/hooks/patch.cpp
               src/fsr/shadow_once.cpp src/capture/shader_patch.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(inventory_test PRIVATE src)
target_link_libraries(inventory_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME inventory COMMAND inventory_test)
set_tests_properties(inventory PROPERTIES RESOURCE_LOCK log)

add_executable(bench_test tests/bench_test.cpp src/diag/bench.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(bench_test PRIVATE src)
add_test(NAME bench COMMAND bench_test)
set_tests_properties(bench PROPERTIES RESOURCE_LOCK log)

add_executable(shader_patch_test tests/shader_patch_test.cpp src/capture/shader_patch.cpp)
target_include_directories(shader_patch_test PRIVATE src)
target_link_libraries(shader_patch_test PRIVATE d3d12 d3dcompiler)
add_test(NAME shader_patch COMMAND shader_patch_test)

add_executable(shader_patch_gpu_test tests/shader_patch_gpu_test.cpp src/capture/shader_patch.cpp)
target_include_directories(shader_patch_gpu_test PRIVATE src)
target_link_libraries(shader_patch_gpu_test PRIVATE d3d12 d3dcompiler)

# Calculs du jeu réécrits, comparés à ceux du jeu si on donne le dossier de ses shaders (voir le test).
add_executable(compute_shaders_test tests/compute_shaders_test.cpp)
target_include_directories(compute_shaders_test PRIVATE src)
target_link_libraries(compute_shaders_test PRIVATE d3d11 d3dcompiler)
add_test(NAME compute_shaders COMMAND compute_shaders_test)

add_executable(mesh_bounds_test tests/mesh_bounds_test.cpp)
target_include_directories(mesh_bounds_test PRIVATE src)
add_test(NAME mesh_bounds COMMAND mesh_bounds_test)

# Relevé des ombres sur de vrais tampons de la carte graphique, hors jeu.
add_executable(shadow_census_test tests/shadow_census_test.cpp src/capture/shadow_census.cpp src/capture/constants.cpp
               src/fsr/list_state.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(shadow_census_test PRIVATE src)
target_link_libraries(shadow_census_test PRIVATE d3d12 dxgi)
add_test(NAME shadow_census COMMAND shadow_census_test)
set_tests_properties(shadow_census PROPERTIES RESOURCE_LOCK log)

# Objets dessinés mais cachés, sur de vrais dessins de la carte graphique logicielle, hors jeu.
add_executable(hidden_census_test tests/hidden_census_test.cpp src/capture/hidden_census.cpp src/capture/constants.cpp
               src/fsr/list_state.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(hidden_census_test PRIVATE src)
target_link_libraries(hidden_census_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME hidden_census COMMAND hidden_census_test)
set_tests_properties(hidden_census PROPERTIES RESOURCE_LOCK log)

# Tri des ombres sur de vrais dessins de la carte graphique logicielle, hors jeu.
add_executable(shadow_trim_test tests/shadow_trim_test.cpp src/fsr/shadow_trim.cpp src/capture/constants.cpp
               src/fsr/list_state.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(shadow_trim_test PRIVATE src)
target_link_libraries(shadow_trim_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME shadow_trim COMMAND shadow_trim_test)
add_test(NAME shadow_trim_unseen COMMAND shadow_trim_test unseen)
add_test(NAME shadow_trim_memory COMMAND shadow_trim_test memory)
set_tests_properties(shadow_trim_memory PROPERTIES RESOURCE_LOCK log)
set_tests_properties(shadow_trim_unseen PROPERTIES RESOURCE_LOCK log)
set_tests_properties(shadow_trim PROPERTIES RESOURCE_LOCK log)

# Saut des objets cachés : vrais dessins sur la carte logicielle, même image, sommets comptés.
add_executable(hidden_skip_test tests/hidden_skip_test.cpp src/fsr/hidden_skip.cpp src/capture/constants.cpp
               src/fsr/list_state.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(hidden_skip_test PRIVATE src)
target_link_libraries(hidden_skip_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME hidden_skip COMMAND hidden_skip_test)
set_tests_properties(hidden_skip PROPERTIES RESOURCE_LOCK log)

# Ombres lointaines à tour de rôle : dessins sautés et constantes branchées, d'une image à l'autre.
add_executable(shadow_cache_test tests/shadow_cache_test.cpp src/fsr/shadow_cache.cpp src/capture/constants.cpp
               src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(shadow_cache_test PRIVATE src)
target_link_libraries(shadow_cache_test PRIVATE d3d12 dxgi)
add_test(NAME shadow_cache COMMAND shadow_cache_test)
set_tests_properties(shadow_cache PROPERTIES RESOURCE_LOCK log)

# Versions des pipelines branchées à la place de celles du jeu.
add_executable(list_hooks_test tests/list_hooks_test.cpp src/fsr/list_hooks.cpp src/fsr/list_state.cpp
               src/fsr/region.cpp src/fsr/shadow_once.cpp src/capture/shader_patch.cpp src/hooks/patch.cpp
               src/diag/hook_cost.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(list_hooks_test PRIVATE src)
target_link_libraries(list_hooks_test PRIVATE d3d12 d3dcompiler)
add_test(NAME list_hooks COMMAND list_hooks_test)
set_tests_properties(list_hooks PROPERTIES RESOURCE_LOCK log)

# Ombres écrites une seule fois : vrais dessins sur la carte logicielle, même image, copie laissée intacte.
add_executable(shadow_once_test tests/shadow_once_test.cpp src/fsr/shadow_once.cpp src/capture/shader_patch.cpp
               src/hooks/patch.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(shadow_once_test PRIVATE src)
target_link_libraries(shadow_once_test PRIVATE d3d12 dxgi d3dcompiler)
add_test(NAME shadow_once COMMAND shadow_once_test)
set_tests_properties(shadow_once PROPERTIES RESOURCE_LOCK log)

# Effacement inutile au chargement : le chargeur du jeu refait avec les mêmes instructions.
add_executable(load_clear_test tests/load_clear_test.cpp src/hooks/load_clear.cpp src/hooks/patch.cpp src/diag/log.cpp
               src/diag/file_watch.cpp)
target_include_directories(load_clear_test PRIVATE src)
add_test(NAME load_clear COMMAND load_clear_test)
set_tests_properties(load_clear PROPERTIES RESOURCE_LOCK log)

# Emplacements de manette vides : un faux Windows sous notre fonction, dans la table d'imports du test.
add_executable(pad_poll_test tests/pad_poll_test.cpp src/hooks/pad_poll.cpp src/hooks/patch.cpp src/diag/log.cpp
               src/diag/file_watch.cpp)
target_include_directories(pad_poll_test PRIVATE src)
target_link_libraries(pad_poll_test PRIVATE xinput)
add_test(NAME pad_poll COMMAND pad_poll_test)
set_tests_properties(pad_poll PROPERTIES RESOURCE_LOCK log)

# Sauts, pas de temps et mémoire des boutons au-dessus de 60 FPS. « time_step_test game <game.bin> » : à la main, sur le vrai code du jeu.
add_executable(time_step_test tests/time_step_test.cpp src/hooks/time_step.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(time_step_test PRIVATE src)
add_test(NAME time_step COMMAND time_step_test ${CMAKE_SOURCE_DIR}/tests/data/bench/park_fsr31_quality_fg_frame_ms.txt)
set_tests_properties(time_step PROPERTIES RESOURCE_LOCK log)

# Commandes répétées de la file de NAMS. « state_filter_test <NAMS.exe> » : à la main, sur le vrai code de NAMS.
add_executable(state_filter_test tests/state_filter_test.cpp src/hooks/state_filter.cpp src/hooks/time_step.cpp src/diag/log.cpp
               src/diag/file_watch.cpp)
target_include_directories(state_filter_test PRIVATE src)
add_test(NAME state_filter COMMAND state_filter_test)
set_tests_properties(state_filter PROPERTIES RESOURCE_LOCK log)

# Petits à-coups : le rapport nomme la fonction qui attend et celle qui travaille.
add_executable(hitch_sampler_test tests/hitch_sampler_test.cpp src/bench/hitch_sampler.cpp)
target_include_directories(hitch_sampler_test PRIVATE src)
target_link_libraries(hitch_sampler_test PRIVATE winmm)
add_test(NAME hitch_sampler COMMAND hitch_sampler_test)
add_test(NAME hitch_sampler_lanes COMMAND hitch_sampler_test lanes)

# Modèles allégés : mêmes triangles, moins de sommets.
add_executable(mesh_weld_test tests/mesh_weld_test.cpp)
target_include_directories(mesh_weld_test PRIVATE src)
add_test(NAME mesh_weld COMMAND mesh_weld_test)

add_executable(keep_awake_test tests/keep_awake_test.cpp)
target_include_directories(keep_awake_test PRIVATE src)
target_link_libraries(keep_awake_test PRIVATE powrprof)
add_test(NAME keep_awake COMMAND keep_awake_test)

add_executable(region_test tests/region_test.cpp src/fsr/region.cpp)
target_include_directories(region_test PRIVATE src)
add_test(NAME region COMMAND region_test)

add_executable(transparents_test tests/transparents_test.cpp src/fsr/transparents.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(transparents_test PRIVATE src)
target_link_libraries(transparents_test PRIVATE d3d12)
add_test(NAME transparents COMMAND transparents_test)

add_executable(jitter_test tests/jitter_test.cpp src/fsr/jitter.cpp)
target_include_directories(jitter_test PRIVATE src)
add_test(NAME jitter COMMAND jitter_test)

# Mouvements donnés à FSR et à la génération d'images : les vrais shaders, sur la carte logicielle.
add_executable(motion_shader_test tests/motion_shader_test.cpp src/capture/shader_patch.cpp)
target_include_directories(motion_shader_test PRIVATE src)
target_link_libraries(motion_shader_test PRIVATE d3d11 d3dcompiler)
add_test(NAME motion_shader COMMAND motion_shader_test)

add_executable(blur_force_test tests/blur_force_test.cpp src/fsr/blur_force.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(blur_force_test PRIVATE src)
target_link_libraries(blur_force_test PRIVATE shell32 ole32)
add_test(NAME blur_force COMMAND blur_force_test)
set_tests_properties(blur_force PROPERTIES RESOURCE_LOCK log)

# P6 : la suite de jitter du plugin contre celle de la vraie DLL d'AMD.
add_executable(jitter_ffx_test tests/jitter_ffx_test.cpp src/fsr/jitter.cpp)
target_include_directories(jitter_ffx_test PRIVATE src)
target_include_directories(jitter_ffx_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
add_test(NAME jitter_ffx COMMAND jitter_ffx_test "${FFX_DIR}/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll")

# Benchmark intégré au jeu (SPEC_BENCH.md). Activé par défaut depuis la validation de B1 (coût au repos non mesurable).
# Dépendances : python -I tools/fetch_bench_deps.py (Dear ImGui et la police Noto Sans).
option(NIER_FSR_BENCH "Module de benchmark dans nier_fsr.dll" ON)
if(NIER_FSR_BENCH)
    set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
    set(NOTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/noto-sans")
    if(NOT EXISTS "${IMGUI_DIR}/imgui.h" OR NOT EXISTS "${NOTO_DIR}/NotoSans-Regular.ttf")
        message(FATAL_ERROR "Dépendances du benchmark absentes : python -I tools/fetch_bench_deps.py")
    endif()
    add_library(nier_fsr_imgui STATIC
        "${IMGUI_DIR}/imgui.cpp"
        "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp"
        "${IMGUI_DIR}/imgui_widgets.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_dx12.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_win32.cpp")
    target_include_directories(nier_fsr_imgui SYSTEM PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
    # Code tiers : pas de /W4 ni d'avertissements à corriger.
    target_compile_options(nier_fsr_imgui PRIVATE /W0)
    target_compile_definitions(nier_fsr_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(nier_fsr_imgui PUBLIC d3d12 dxgi d3dcompiler)
    target_sources(nier_fsr PRIVATE src/bench/stats.cpp src/bench/json.cpp src/bench/results.cpp
                   src/bench/gpu_timer.cpp src/bench/gpu_gaps.cpp src/bench/system_info.cpp src/bench/metrics.cpp
                   src/bench/game_state.cpp src/bench/screen.cpp src/bench/toml.cpp src/bench/scene.cpp
                   src/bench/driver.cpp src/bench/run_safety.cpp src/bench/controller.cpp
                   src/bench/report.cpp src/bench/ui.cpp src/bench/gfx.cpp src/bench/input_block.cpp
                   src/bench/overlay.cpp src/bench/menu_press.cpp src/bench/game_jump.cpp
                   src/bench/game_camera.cpp src/bench/camera_path.cpp
                   src/bench/choreography.cpp src/bench/fight.cpp src/bench/tape.cpp src/bench/actors.cpp src/bench/player_bot.cpp
                   src/bench/camera_trace.cpp src/bench/stall_sampler.cpp src/bench/hitch_sampler.cpp
                   src/bench/screen_pacing.cpp)
    # Police de l'interface, intégrée à la DLL comme ressource.
    enable_language(RC)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/bench_font.rc" "BENCH_FONT RCDATA \"${NOTO_DIR}/NotoSans-Regular.ttf\"
")
    target_sources(nier_fsr PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/bench_font.rc")
    target_link_libraries(nier_fsr PRIVATE nier_fsr_imgui bcrypt version shell32 ole32 dxguid)
    target_compile_definitions(nier_fsr PRIVATE NIER_FSR_BENCH=1)
    # Table des fonctions (nier_fsr.map) : pour lire une pile d'appels après un blocage.
    target_link_options(nier_fsr PRIVATE /MAP)

    # Le module de mesure sur une vraie file de la carte graphique, hors jeu (images simulées).
    # Idle time of the graphics card between two submissions, on the software adapter.
    add_executable(gpu_gaps_test tests/gpu_gaps_test.cpp src/bench/gpu_gaps.cpp src/fsr/list_state.cpp src/diag/log.cpp
                   src/diag/file_watch.cpp)
    target_include_directories(gpu_gaps_test PRIVATE src)
    target_link_libraries(gpu_gaps_test PRIVATE d3d12 dxgi)
    add_test(NAME gpu_gaps COMMAND gpu_gaps_test)
    set_tests_properties(gpu_gaps PROPERTIES RESOURCE_LOCK log)

    add_executable(bench_metrics_test tests/bench_metrics_test.cpp src/bench/metrics.cpp src/bench/gpu_timer.cpp
                   src/bench/system_info.cpp src/bench/stats.cpp src/bench/json.cpp src/bench/results.cpp
                   src/fsr/upscaler.cpp src/fsr/framegen.cpp src/fsr/hudless.cpp src/menu/menu.cpp src/diag/log.cpp src/diag/file_watch.cpp
                   src/bench/screen_pacing.cpp src/hooks/patch.cpp)
    target_include_directories(bench_metrics_test PRIVATE src)
    target_include_directories(bench_metrics_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
    target_link_libraries(bench_metrics_test PRIVATE d3d12 dxgi d3dcompiler user32 shell32 bcrypt version winmm)
    target_compile_definitions(bench_metrics_test PRIVATE NIER_FSR_VERSION="${PROJECT_VERSION}")
    add_test(NAME bench_metrics COMMAND bench_metrics_test)
    set_tests_properties(bench_metrics PROPERTIES RESOURCE_LOCK log)

    # B2 : écrans rejoués sur des images enregistrées en jeu, TOML, scènes, commande run, cycle de sécurité.
    add_executable(bench_b2_test tests/bench_b2_test.cpp src/bench/screen.cpp src/bench/toml.cpp src/bench/scene.cpp
                   src/bench/camera_path.cpp src/bench/choreography.cpp
                   src/bench/fight.cpp src/bench/tape.cpp
                   src/bench/run_safety.cpp src/bench/system_info.cpp src/bench/json.cpp src/bench/results.cpp
                   src/bench/stats.cpp src/fsr/upscaler.cpp src/fsr/framegen.cpp src/fsr/hudless.cpp src/menu/menu.cpp
                   src/diag/log.cpp src/diag/file_watch.cpp)
    target_include_directories(bench_b2_test PRIVATE src)
    target_include_directories(bench_b2_test SYSTEM PRIVATE "${FFX_DIR}/ffx-api/include/ffx_api")
    target_link_libraries(bench_b2_test PRIVATE d3d12 dxgi d3dcompiler user32 shell32 bcrypt version)
    target_compile_definitions(bench_b2_test PRIVATE NIER_FSR_VERSION="${PROJECT_VERSION}")
    add_test(NAME bench_b2 COMMAND bench_b2_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bench_states"
             "${CMAKE_CURRENT_SOURCE_DIR}/bench")

    # B3 : écrans de l'interface dessinés sur la carte graphique (images dans <build>/bench_ui), lecture des résultats.
    add_executable(bench_ui_test tests/bench_ui_test.cpp src/bench/ui.cpp src/bench/gfx.cpp src/bench/report.cpp
                   src/bench/json.cpp src/bench/results.cpp src/bench/stats.cpp)
    target_include_directories(bench_ui_test PRIVATE src)
    target_link_libraries(bench_ui_test PRIVATE nier_fsr_imgui)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bench_ui")
    add_test(NAME bench_ui COMMAND bench_ui_test "${NOTO_DIR}/NotoSans-Regular.ttf" "${CMAKE_CURRENT_BINARY_DIR}/bench_ui")

    add_executable(bench_imgui_test tests/bench_imgui_test.cpp)
    target_link_libraries(bench_imgui_test PRIVATE nier_fsr_imgui)
    add_test(NAME bench_imgui COMMAND bench_imgui_test "${NOTO_DIR}/NotoSans-Regular.ttf")
endif()

# Mode labo du benchmark (tools/bench) : tests Python sur un faux dossier de sauvegardes.
# Statistiques, JSON et fichier de commande du benchmark : code pur, compilé même sans le module. Le test écrit un
# fichier de résultats exemple, que le schéma Python (bench_lab) vérifie ensuite.
add_executable(bench_stats_test tests/bench_stats_test.cpp src/bench/stats.cpp src/bench/json.cpp
               src/bench/results.cpp src/diag/bench.cpp src/diag/log.cpp src/diag/file_watch.cpp)
target_include_directories(bench_stats_test PRIVATE src)
set(BENCH_SAMPLE "${CMAKE_CURRENT_BINARY_DIR}/bench_sample_results.json")
add_test(NAME bench_stats COMMAND bench_stats_test "${BENCH_SAMPLE}"
         "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bench/park_fsr31_quality_fg_frame_ms.txt")
set_tests_properties(bench_stats PROPERTIES RESOURCE_LOCK log FIXTURES_SETUP bench_sample)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME bench_lab COMMAND "${Python3_EXECUTABLE}" -I -m unittest discover
             -s "${CMAKE_CURRENT_SOURCE_DIR}/tools/bench/tests" -t "${CMAKE_CURRENT_SOURCE_DIR}/tools/bench/tests")
    set_tests_properties(bench_lab PROPERTIES ENVIRONMENT "NIERBENCH_SAMPLE=${BENCH_SAMPLE}"
                         FIXTURES_REQUIRED bench_sample)
endif()
