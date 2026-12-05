# NieR:Automata — FSR 3.1 pour YoRHa Protocol (Direct3D 12)

Spécification de développement. Rédigée le 2026-12-05 à partir d'une analyse de l'installation réelle de l'utilisateur. Destinée à l'agent qui fera le développement.

> **Règle d'or :** tout ce qui est marqué **[VÉRIFIÉ]** a été constaté sur la machine. Tout ce qui est marqué **[HYPOTHÈSE]** doit être vérifié avant de coder dessus. Ne pas transformer une hypothèse en fait dans le code ou les messages à l'utilisateur.

---

## 1. Objectif

Ajouter à NieR:Automata, lancé par YoRHa Protocol (YP) avec le backend **Direct3D 12** de NAMS, les technologies modernes suivantes, réglables **depuis le menu Options du jeu** :

| Fonction | Technologie | Réglages |
|---|---|---|
| Anti-aliasing temporel | FSR 3.1 en mode « Native AA » (échelle 1.0) | On / Off, netteté |
| Upscaler | FSR 3.1 Upscaler | Off, Native AA, Quality (1.5x), Balanced (1.7x), Performance (2x), Ultra Performance (3x), netteté |
| Génération d'images | FSR 3.1 Frame Generation | On / Off |
| Petites optimisations | réglages NAMS existants (§ 7) | via le même menu |

Usage **strictement personnel**. Pas de redistribution de code ou de binaires de YP/NAMS.

**Pas de réécriture d'algorithmes :** on intègre le **AMD FidelityFX SDK** (licence MIT, open source), on ne recode pas FSR. « Maison » veut dire : l'intégration, la capture des ressources et le menu sont faits par nous.

---

## 2. Machine cible [VÉRIFIÉ]

- Windows 11 Pro (build 26300), compte sans droits admin dans le terminal de Claude.
- GPU : **AMD Radeon RX 7700 XT** (RDNA 3, 12 Go). Pas de FSR 4 (exige RDNA 4) : viser FSR 3.1.
- Écran principal : MSI **MAG 274Q X24**, 2560x1440, le jeu le pilote à **240 Hz**. Écran secondaire XB253Q.
- Performances mesurées par l'utilisateur, sans mod d'upscaling : **~150 FPS** de moyenne (Ville en ruines, camp de la Résistance). Objectif : **240 FPS affichés**.
- Outils de build présents : **MSVC 14.51** (Build Tools 2026, `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat x64`), **CMake** (`C:\Program Files\CMake\bin`), Python 3.12 (`C:\Users\malek\AppData\Local\Programs\Python\Python312`), mingw `objdump`/`strings` (`C:\Program Files\mingw64\bin`), ffmpeg/ffprobe. Pas de Rust installé.

## 3. Installation du jeu et de YP [VÉRIFIÉ]

| Élément | Chemin |
|---|---|
| Jeu (Steam, version 2021+) | `C:\Program Files (x86)\Steam\steamapps\common\NieRAutomata` |
| Config NAMS / YP | `<jeu>\nams\` (`nams.toml`, `lodmod.toml`, `naiom.toml`, `texture_injection.toml`…) |
| Launcher YP 4.0.1 | `D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher\` |
| `NAMS.exe` (hôte du jeu) | `<launcher>\assets\bins\NAMS.exe` |
| Plugins | `<launcher>\assets\bins\plugins\` (contient `yorha_protocol.dll`) |
| Journal NAMS | `<launcher>\assets\bins\logs\nams.log` (codes couleur ANSI à retirer pour le lire) |
| Jeu réel exécuté | `<launcher>\assets\bins\runtime\game.bin` (NieRAutomata.exe préparé par NAMS) |
| Raccourcis Bureau | « NieR Automata (YoRHa Protocol) » = `NAMS.exe run --nier-path …` ; « YoRHa Protocol Launcher (mods) » = interface du launcher |

**Attention :** une mise à jour du launcher remplace le dossier `bins\` (y compris `plugins\`). Prévoir un script d'installation qui recopie notre plugin.

### 3.1 Ce qu'est NAMS (important pour l'architecture)

- `NAMS.exe` lance le jeu **dans son propre processus** et charge `game.bin`. Le module principal du processus est `NAMS.exe`, pas `NieRAutomata.exe`. Tout code qui fait `GetModuleHandle(NULL)` ou `GetModuleFileName(NULL)` obtient `NAMS.exe` / le dossier `bins`.
- En mode D3D12, NAMS **traduit lui-même** les commandes D3D11 du jeu en D3D12 (réglages `lodmod.d3d12.command_stream_thread` : « Translates the game's draw commands on a worker thread », `recording_thread`). Il n'y a donc **pas** de device D3D11 natif à intercepter. `d3d11on12.dll` est chargé dans le processus, mais l'image finale passe par une swap chain D3D12.
- Le choix du backend : `lodmod.toml` → `d3d12_backend = true` (écrit par le menu Options du jeu). L'utilisateur **exige le D3D12**. Ne pas proposer de repasser en D3D11.
- Imports de `NAMS.exe` liés au rendu : `dxgi.dll!CreateDXGIFactory1`, `dxgi.dll!DXGIGetDebugInterface1`, `d3d12.dll!D3D12CreateDevice`, `d3d12.dll!D3D12SerializeVersionedRootSignature`, `d3d12.dll!D3D12GetDebugInterface`, `d3d11.dll!D3D11CreateDevice`. Exports de `NAMS.exe` : uniquement `AmdPowerXpressRequestHighPerformance`, `NvOptimusEnablement` (aucune API exportée).
- Commandes en ligne utiles (sans lancer le jeu) : `NAMS.exe help-full`, `NAMS.exe info --json`, `NAMS.exe plugins`, `NAMS.exe config schema` (tous les réglages, en JSON), `NAMS.exe config get <id>`, `NAMS.exe config set lodmod.render_scale=1.5`, `NAMS.exe mcp [<plugin>]` (relie un agent IA au serveur MCP d'un plugin pendant que le jeu tourne).

### 3.2 Le rendu D3D12 de NAMS : ressources nommées [VÉRIFIÉ dans les chaînes de NAMS.exe]

`NAMS.exe` contient un graphe de rendu avec des cibles et des passes nommées, dont :

- Passes : `depth_prepass`, `ssao`, `velocity`, `opaque`, `scene_copy`, `bloom`, `dof`, `hdr_final`, `tone_map`, `fades`, `presented`, `god_rays`, `sssss_skin`…
- Fonctions : `SubmitVelocityPasses`, `SubmitSceneCopyAndVelocityBlurPasses`, `UpscaleToBackBuffer`, `BindCameraParamsAndDitherNoise`, `BindViewConstantBuffer`, `cModelShaderModule_DrawVelocity`, `cGraphics_ClearSceneTargets`.
- Descriptions : « Scene colour target being drawn (R11G11B10F, render size) », « Scene ring target the SMAA tone map draws into », `scene_previous` (« Scene ring target of the last frame »), `scene_presented`, `g_VelocityTexture`, `camera_velocity`.
- **Crucial :** « Camera and object velocity; **the slot runs only with motion blur** ». Les vecteurs de mouvement n'existent que si le flou de mouvement du jeu est activé.

[HYPOTHÈSE] Ces noms sont exposés quelque part (serveur MCP de NAMS, structure interne accessible aux plugins first-party). À vérifier en phase 1.

### 3.3 Système de plugins de NAMS [VÉRIFIÉ en partie]

- NAMS charge chaque DLL de `bins\plugins\` qui exporte **`nams_plugin_entry`** (sinon : log « 0 exports no nams_plugin_entry: not a NAMS plugin »).
- `yorha_protocol.dll` exporte `nams_plugin_entry` **et** `nams_first_party_entry`. L'une des deux entrées compare son 1ᵉʳ argument à la constante magique `0x36f240b679ccb0a5` puis lit une structure hôte passée en 2ᵉ argument (champs aux offsets `0x80`, `0x1d8`), 3ᵉ et 4ᵉ arguments stockés en globales. RVA des exports : `0x97b3ff` et `0x9a7128` (ordre nom↔RVA à confirmer avec la table des ordinaux). **[HYPOTHÈSE]** l'entrée first-party donne accès à plus d'API que l'entrée publique.
- Réglages de plugin : un plugin déclare ses réglages par un **descripteur JSON** (`descriptor_version: 1`, `plugin`, `title`, `store: { path, format: json|toml }`, `settings: [ { key, label, type: bool|int|float|string|enum, default, group, description, range, ui… } ]`). Ceux de YP sont intégrés (« source: built-in », catégorie `plugins.yorha_protocol`). Les chaînes `.config.json` et `_internal/config_schema.json` suggèrent l'emplacement du descripteur d'un plugin tiers. **[HYPOTHÈSE]** à confirmer.
- `nams.toml` → `ingame_settings = true` : « Add the NAMS tab and the NAMS rows to the in-game options menu ». **[HYPOTHÈSE]** les réglages d'un plugin tiers apparaissent dans cet onglet. C'est **le** point qui décide de la stratégie de menu (§ 6).
- Serveurs MCP : chaque plugin peut servir `\\.\pipe\nams-mcp-<plugin>` ; YP a un serveur MCP d'éditeurs sur `http://127.0.0.1:47820/mcp` (réglage `plugins.yorha_protocol.editorMcpEnabled`). Utile pour inspecter le jeu en direct pendant le dev.
- Ordre de démarrage observé dans `nams.log` : `plugins dir` → mods → `[GameMods]` → `Calling ON_PRE_GRAPHICS_INIT callback` → `[Graphic]` (proxys) → `Graphic startup` → `Calling ON_POST_GRAPHICS_INIT callback`. Les plugins sont donc chargés **avant** la création du device et de la swap chain.

## 4. Ce qu'on a appris de NierASR (mod 843) [VÉRIFIÉ]

NierASR 1.3 (archive `D:\Download\NierASR 1.3 843 1.3 2026-12-02T00-47Z minHhBC5C.zip`, copie dans `D:\Games\Mods-NieR\NierASR`) est un DLL fermé `dinput8.dll` + bibliothèques FSR/XeSS/DLSS/Streamline. Il ne fonctionne pas sous NAMS D3D12 :

1. Il intercepte `D3D11CreateDevice` dans l'IAT de `GetModuleHandle(NULL)` (= `NAMS.exe`). En D3D12, NAMS n'appelle jamais cette fonction : le mod ne s'initialise jamais (lu en mémoire : chemin de base vide, aucun journal, aucune bibliothèque FSR/XeSS chargée).
2. Tout son pipeline repose sur l'interception des draws D3D11 et sur une swap chain D3D11 (« the swap chain device is not a Direct3D 11 device »).
3. Il doit être placé dans `nams\thirdparty\graphic\NierASR\` (proxy) pour que NAMS lui route `DirectInput8Create`. Dans `thirdparty\game\` il ne s'active pas.
4. **F6 est le raccourci « Max Speed » de YP** (`keybinds.yorha_protocol.max_speed`), pas celui de NierASR. Ne jamais utiliser F6 pour notre plugin.

**Nettoyage à faire en phase 0 (avec l'accord de l'utilisateur) :** retirer `nams\thirdparty\graphic\NierASR\`, les 13 DLL de NierASR copiées dans `<jeu>\` et dans `<launcher>\assets\bins\`, et les dossiers vides `NierASR\` créés aux deux endroits. La sauvegarde reste dans `D:\Games\Mods-NieR\NierASR`.

On réutilise seulement les idées, pas le code : NierASR prouve qu'un upscaler temporel sur NieR est faisable si on contrôle le jitter et les vecteurs de mouvement.

## 5. Architecture cible

Un plugin NAMS : **`nier_fsr.dll`** (C++20, MSVC, CMake), déposé dans `bins\plugins\`.

```
nier_fsr.dll
├── entry/        nams_plugin_entry, log, chargement de la config
├── hooks/        interception D3D12/DXGI (IAT de NAMS.exe + vtables)
├── capture/      identification des ressources : couleur scène, profondeur, vitesse
├── camera/       jitter de projection + paramètres caméra (near/far/FOV)
├── fsr/          contexte ffx-api : upscale, AA natif, frame generation
├── settings/     descripteur de réglages NAMS (+ repli overlay si besoin)
└── diag/         journal, compteurs de perf, vues de debug
```

### 5.1 Interception

- Hooker dans l'IAT de `NAMS.exe` : `D3D12CreateDevice` (récupérer le device), `CreateDXGIFactory1` → vtable de la factory → `CreateSwapChainForHwnd` (récupérer la queue et la swap chain, ou la **remplacer** pour la frame generation, § 5.4).
- Hooker `ID3D12CommandQueue::ExecuteCommandLists` et `IDXGISwapChain::Present` pour cadencer.
- [HYPOTHÈSE] Si l'API plugin de NAMS fournit des callbacks de rendu (`ON_PRE_GRAPHICS_INIT`, `ON_POST_GRAPHICS_INIT` existent), les préférer aux hooks.

### 5.2 Capture des ressources

FSR a besoin, chaque image : couleur à la résolution de rendu, profondeur, vecteurs de mouvement, jitter, tailles, near/far/FOV, delta de temps, indicateur de « reset » (coupure caméra).

- Couleur : cible scène **R11G11B10F** à la résolution de rendu (avant tonemap = HDR → `FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE`), ou sortie du tonemap (LDR). Choisir le point d'insertion **avant l'interface (HUD)** pour éviter le ghosting du HUD.
- Profondeur : sortie de `depth_prepass`. Déterminer si la profondeur est inversée.
- Mouvement : `velocity` / `g_VelocityTexture`. Déterminer format, échelle, convention (écran ou UV, signe, unité) et forcer la passe sans appliquer le flou (l'effet est lié au motion blur, cf. § 3.2).
- Méthodes possibles, dans l'ordre de préférence : (1) API ou MCP de NAMS qui expose le graphe ; (2) suivi des créations de ressources (`CreateCommittedResource`/`CreatePlacedResource`, formats, tailles) et des passes (barrières, `OMSetRenderTargets` de NAMS) ; (3) signatures de shaders.

### 5.3 Jitter

Sans jitter sub-pixel, FSR ne fait ni vrai AA ni upscaling de qualité. Il faut décaler la matrice de projection du jeu chaque image (séquence Halton fournie par `ffxQuery` / `FfxApiQueryDescUpscaleGetJitterOffset`).

- Piste : `BindCameraParamsAndDitherNoise` / `BindViewConstantBuffer` (noms présents dans NAMS) : patcher le constant buffer caméra au moment du bind.
- Le jitter doit **aussi** être retiré des vecteurs de mouvement (ou signalé à FSR) et ne pas faire trembler les passes en espace écran (SSAO, ombres, UI).

### 5.4 Intégration FSR 3.1

- SDK : **AMD FidelityFX SDK 1.1.x**, API `ffx-api` (`amd_fidelityfx_dx12.dll` signé par AMD + en-têtes `ffx_api.h`, `ffx_upscale.h`, `ffx_framegeneration.h`). Licence MIT. Télécharger depuis le dépôt GitHub officiel GPUOpen (vérifier la dernière version et la compatibilité RDNA 3).
- Upscaler / AA natif : `ffxCreateContext` (`ffxCreateContextDescUpscale`, maxRenderSize, maxUpscaleSize, flags HDR / depth inverted / auto-exposure), puis `ffxDispatch` (`ffxDispatchDescUpscale`) avec couleur, profondeur, vecteurs, jitter, motionVectorScale, renderSize, upscaleSize, sharpness, frameTimeDelta, cameraNear/Far/FovAngleVertical, reset.
- Résolution de rendu réduite : piloter `lodmod.render_scale` (0.5…4.0, NAMS le gère dans toutes les cibles) **[HYPOTHÈSE]** puis remplacer `UpscaleToBackBuffer` par la sortie FSR. Sinon, redimensionner nous-mêmes les cibles.
- Frame generation : remplacer la swap chain de NAMS par celle de FSR (`ffxCreateContextDescFrameGenerationSwapChainForHwndDX12`) dans le hook `CreateSwapChainForHwnd`, puis configurer `ffxConfigureDescFrameGeneration` (callback de présentation, HUD-less color si disponible). Gérer les passages à 60 FPS imposés par NAMS (cinématiques, piratage : `fps_cap_in_events`, `fps_cap_in_hacking`).
- **AFMF 2** (pilote AMD) et la frame generation FSR ne doivent jamais tourner ensemble : l'indiquer dans le menu et le journal.

## 6. Menu dans les options du jeu

Ordre de préférence :

1. **Réglages déclarés à NAMS** (descripteur JSON § 3.3) qui apparaissent dans l'onglet NAMS du menu Options du jeu et dans le launcher. C'est ce que veut l'utilisateur : « un bouton Frame Generation, Upscaler, comme dans les jeux récents ».
2. Si les plugins tiers n'apparaissent pas dans le menu du jeu : demander à l'équipe YP (§ 10), et en attendant un **overlay ImGui** façon menu du jeu (touche par défaut : **Origine/Home**, jamais F6).

Réglages proposés :

| id | type | défaut | rôle |
|---|---|---|---|
| `nier_fsr.mode` | enum | `off` | off, native_aa, quality, balanced, performance, ultra_performance |
| `nier_fsr.sharpness` | float 0..1 | 0.5 | netteté RCAS |
| `nier_fsr.frame_generation` | bool | false | FSR 3.1 FG |
| `nier_fsr.debug_overlay` | bool | false | affiche FPS réels/affichés, mode, temps GPU FSR |
| `nier_fsr.debug_view` | enum | `none` | none, depth, motion_vectors, reactive (pour la mise au point) |

Changer de mode doit recréer le contexte FSR sans redémarrer le jeu (quand c'est possible).

## 7. « Petites optis » déjà disponibles dans NAMS [VÉRIFIÉ, `NAMS.exe config schema`]

À exposer ou à documenter dans le même menu, sans rien recoder :

- `lodmod.constant_buffer_dedup`, `lodmod.constant_buffer_upload_on_bind` : gains de perf (« Increases performance »).
- `lodmod.decrease_stutter_during_grid_loading` : moins de saccades au chargement de la carte.
- `lodmod.msaa_per_pixel` (+ `msaa_per_pixel_terrain`) : MSAA bien moins cher. `msaa_prepass_fix` et `msaa_shadow_mask_fix` sont déjà actifs. Le MSAA du jeu est une alternative d'AA immédiate.
- `lodmod.fxaa` : actuellement **activé** par l'utilisateur. À **désactiver automatiquement** quand le mode FSR n'est pas `off`, puis à remettre.
- `lodmod.fps_limit` (240 actuellement), `fps_uncap_in_gameplay` (true). Avec la FG : limiter les FPS réels à la moitié du rafraîchissement (120).

État actuel de `lodmod.toml` (modifié par l'utilisateur dans le jeu) : `enabled = true`, `lod_multiplier = 0`, `layout_spawn_range = 150`, `bloom_reference_height = 2160`, `shadow_resolution = 8192`, `shadow_distance_minimum = 70`, `disable_manual_culling = true`, `fps_uncap_in_gameplay = true`, `fps_limit = 240`, `fxaa = true`, `d3d12_backend = true`. Copie d'origine : `lodmod.toml.bak`.

## 8. Phases et critères d'acceptation

Chaque phase se termine par un test de l'utilisateur en jeu. Ne pas passer à la suivante sans critère atteint.

**Phase 0 — préparation (1 session)**
- Nettoyage NierASR (§ 4), avec accord.
- Dépôt git dans `D:\Projet\nier-fsr-yp`, CMake, build MSVC x64, script `install.ps1` (copie dans `bins\plugins\`, sauvegarde de l'ancienne version) et `uninstall.ps1`.
- ✅ `NAMS.exe plugins` liste `nier_fsr.dll`, le jeu démarre, `nams.log` montre qu'il est chargé, notre journal `nier_fsr.log` est écrit.

**Phase 1 — preuve de faisabilité (le point de non-retour)**
- Signature exacte de `nams_plugin_entry` (désassembler l'appel côté `NAMS.exe` et l'entrée de `yorha_protocol.dll`).
- Un réglage booléen visible **dans le menu Options du jeu**.
- Récupération du device D3D12, de la queue et de la swap chain.
- Identification et copie (dans une texture à nous) de la couleur scène, de la profondeur et des vecteurs de mouvement, avec une vue de debug.
- ✅ L'utilisateur voit le réglage dans le menu, et la vue de debug montre une profondeur et des vecteurs cohérents en bougeant la caméra.
- ❌ Si l'une de ces briques est impossible : s'arrêter, documenter, et écrire à l'équipe YP (§ 10).

**Phase 2 — FSR 3.1 Native AA**
- Jitter, dispatch FSR à l'échelle 1.0, point d'insertion avant le HUD.
- ✅ Bords lisses (cheveux de 2B, herbe, câbles), pas de ghosting visible sur 2B en mouvement ni sur le HUD, coût < 1,5 ms.

**Phase 3 — Upscaler**
- Modes Quality → Ultra Performance, recréation du contexte à chaud.
- ✅ En Quality : FPS réels > 150, image proche du natif.

**Phase 4 — Frame Generation**
- Remplacement de la swap chain, cadence avec les limites NAMS, gestion cinématiques/piratage/menus.
- ✅ ~240 FPS affichés sur le MAG 274Q, pas de saccade, HUD propre, pas de plantage en passant cinématique ↔ jeu.

**Phase 5 — finitions**
- Menu complet, réglages par défaut, overlay de debug, robustesse (Alt+Tab, changement de résolution, chargement de partie, mise à jour de YP qui casse : message clair au lieu d'un plantage).

## 9. Méthode de travail et de test

- L'utilisateur lance le jeu ; l'agent n'a pas d'accès à l'écran. Tout doit passer par **le journal** (`nier_fsr.log` à côté du plugin, avec horodatage), **`nams.log`**, et des **captures de debug** écrites sur disque (PNG des vues profondeur/mouvement).
- Lecture mémoire en direct possible sans admin (même utilisateur) : voir `tools/peek.py` (lecture des modules et des IAT du processus `NAMS`).
- Ne jamais modifier les fichiers de YP/NAMS (`NAMS.exe`, `game.bin`, `yorha_protocol.dll`). Tout passe par notre plugin et par les réglages `nams\*.toml`.
- Fichiers de config modifiés : faire une copie `.bak` avant, et ne les éditer **que jeu fermé** (le jeu réécrit ses réglages en quittant).
- Toute DLL tierce téléchargée (FidelityFX SDK) : vérifier la signature AMD et la provenance (dépôt officiel GPUOpen).
- Messages à l'utilisateur en français, simples. Il n'est pas développeur graphique.

## 10. Risques

| Risque | Effet | Parade |
|---|---|---|
| Pas de SDK de plugins publié | Phase 1 longue, en aveugle | Rétro-analyse ciblée ; contacter l'équipe YP |
| L'entrée publique des plugins donne trop peu d'accès | Pas de menu intégré / pas de ressources | Hooks D3D12 indépendants + overlay ; demande à YP |
| Vecteurs de mouvement seulement avec motion blur | Pas de vecteurs, ou flou à l'écran | Forcer la passe sans l'effet ; sinon vecteurs caméra reconstruits depuis la profondeur (qualité moindre sur les objets mobiles) |
| Mise à jour de YP | Plugin cassé | Vérifier la version (`NAMS.exe -V`, actuellement 4.0.1) au démarrage, désactivation propre |
| Conflit avec AFMF 2 / overlays (Steam, Adrenalin) | Saccades | Détection et avertissement |
| HDR (`lodmod.disable_hdr`) | Couleurs fausses | Gérer l'espace colorimétrique de la swap chain |

## 11. Message à envoyer à l'équipe YP (en parallèle de la phase 1)

À poster sur la page Nexus de YoRHa Protocol (mod 772) ou leur Discord. Le leur faire relire par l'utilisateur avant.

> Hi! I'm trying to write a personal NAMS plugin that adds AMD FSR 3.1 (native AA, upscaling, frame generation) to the D3D12 backend, with its settings in the in-game NAMS options tab. Is there documentation or a header for the third-party plugin ABI (`nams_plugin_entry`), a way to register settings that show up in the in-game menu, and access to the render graph targets (scene colour, `depth_prepass`, `velocity`) and the camera constant buffer for sub-pixel jitter? I noticed the velocity pass only runs with motion blur enabled. Would you consider exposing it, or integrating FSR in the D3D12 backend directly? Setup: RX 7700 XT, YP 4.0.1, D3D12 backend. Thanks for the amazing work!

## Annexes

- `notes/` : sorties brutes de l'analyse (schéma NAMS, aide complète, chaînes).
- `tools/peek.py` : lecture des IAT et modules du processus en cours.
