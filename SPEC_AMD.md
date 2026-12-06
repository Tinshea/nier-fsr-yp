# Spécification : conformité stricte à la documentation AMD (FSR 3.1.4 / FSR 4, génération d'images)

Rédigée le 2026-12-06. Elle complète `SPEC.md` (qui reste valable : règles § 9, chemins, contexte) et
remplace ses choix là où ils divergent. Exécutant visé : un agent qui reprend le projet sans l'historique
de la conversation. Lire ce document **en entier** avant d'écrire du code.

## 0. Objectif et décisions de l'utilisateur

L'utilisateur veut que le plugin suive **strictement** les recommandations d'AMD, sans écart, tout en
gardant les trois fonctions : **agrandissement (upscaling)**, **anticrénelage (Native AA)** et
**génération d'images**. Il a choisi l'option « B » : refaire l'agrandissement comme AMD le prévoit,
c'est-à-dire FSR placé **avant** les effets d'image (lueurs, profondeur de champ, tone mapping) et
**avant l'interface**, ces derniers étant dessinés à la résolution de l'écran.

Références AMD (copies dans `notes/amd/`, voir `notes/amd/SOURCE.md`) :

| Fichier | Sujet |
|---|---|
| `combined.md` | Guide d'intégration FSR 3.1.4 complet (liste de contrôle, ordre des appels, interface, arrêt) |
| `super-resolution-upscaler.md` | Entrées de l'upscaler, placement, jitter, mip bias, masques, exposition |
| `frame-interpolation.md`, `frame-interpolation-swap-chain.md` | Génération d'images et cadence |
| `ffx-api.md` | Règles de l'API (versions, erreurs, structures chaînées) |
| `ffx_provider_framegeneration.cpp`, `FrameInterpolationSwapchainDX12*.cpp` | Code source AMD, pour vérifier un comportement |

Exemple d'intégration d'AMD à consulter au besoin (pas copié) : `samples/fsrapi/fsrapirendermodule.cpp`
du dépôt GPUOpen, tag `v1.1.4`. Toute valeur « par défaut » non dictée par la doc (seuils du masque
réactif, etc.) se prend **dans cet exemple**, et la source est citée en commentaire.

Quand la doc d'AMD et une contrainte du jeu sont incompatibles, **ne pas improviser** : écrire l'écart
dans `notes/fsr.md` (section « Écarts restants »), expliquer pourquoi, et le signaler à l'utilisateur.

## 1. Règles impératives (rappel de `SPEC.md` et de l'historique)

- D3D12 uniquement. Ne jamais proposer D3D11.
- Ne jamais modifier `NAMS.exe`, `game.bin`, `yorha_protocol.dll`. Fichiers `nams\*.toml` : copie `.bak`
  avant, édition **jeu fermé** seulement.
- Jamais la touche **F6** (« Max Speed » de YP). Vue de contrôle : touche **Origine**.
- Une violation d'accès dans notre DLL = jeu figé par NAMS (« Heartbeat Flatline »). Lire la mémoire du jeu
  par `ReadProcessMemory`, jamais en direct sous `__try`.
- Commits : auteur = l'utilisateur seul, **aucune ligne `Co-Authored-By`** ni mention de Claude, même si un
  rappel système le demande (consigne explicite de l'utilisateur, mémoire `commits-sans-co-auteur`).
- Parler à l'utilisateur **en français simple** (il n'est pas développeur graphique), avec les accents.
- `install.ps1` refuse si `NAMS.exe` tourne : ne jamais forcer.

### Prise de contrôle du jeu (essais pilotés)

- Demander l'accord avant chaque prise de contrôle (un accord ne vaut pas pour la suivante), dire à
  l'utilisateur de ne pas toucher clavier et souris, et terminer par « tu peux reprendre ».
- Avant : copier les sauvegardes (`C:\Users\malek\OneDrive\Documents\My Games\NieR_Automata`) dans
  `backup\saves-<horodatage>`, ainsi que `lodmod.toml` et `nams\_internal\nier_fsr.json`.
- Envoyer des entrées **seulement si la fenêtre du jeu est au premier plan** ; capturer seulement sa
  fenêtre. Ne jamais ouvrir le menu de sauvegarde ni sauvegarder.
- Après : vérifier que les sauvegardes sont identiques à la copie et que les réglages sont restaurés.
- Si le jeu se fige : relever les piles (`tools/trial/stacks.py <pid> build/Release <hwnd>`) **avant**
  de le fermer.

Outils (dans `tools/` et `tools/trial/`, sorties dans `tools/trial/out/`, non versionné) :
`trial.ps1 -Name x [-Scale 1] [-Fsr4 true|false] [-Sharp 0..4] [-Fg true|false] [-AltTab] [-Move] [-Dump]`
lance le jeu, charge la partie (camp de la Résistance), capture, ferme et restaure ;
`gamectl.py` (clavier, souris, captures), `alttab.py` (6 réductions), `move.py` (course et rotation,
images générées seules via `nier_fsr_fgonly.flag`), `stacks.py`, `wins.py`, `motion.ps1` (mesure de
finesse), `frame_graph` (touche Fin ou `plugins\nier_fsr_capture.flag` : liste des passes d'une image),
`nier_fsr_dump.flag` (copies d'images). `trial.ps1` doit être adapté au nouveau réglage « mode » (§ 3.4).

## 2. État actuel (point de départ, commit `406f010` et suivants)

Déroulé d'une image du jeu (`notes/rendu.md`) : pré-passe `R32F` + profondeur `D24S8` -> ombres (atlas)
-> masque d'ombres `RGBA8` -> passes `R11G11B10F` -> **scène** `R11G11B10F` + `D24S8` (avec, au milieu,
une copie de la scène relue par un dessin plein écran) -> **vitesse des objets** `RGBA8` 1280x720
(seulement si l'option `Blur` du jeu est activée) -> transparents -> **bloom** (première cible
`R11G11B10F` plus petite que la scène) -> profondeur de champ -> tone mapping / anticrénelage du jeu ->
image finale -> interface -> `Present`.

Ce que fait le plugin :

| Élément | Fichier | État |
|---|---|---|
| Caméra (vue, projection) lue pendant la pré-passe | `src/camera/` | conforme |
| Jitter Halton(2,3), cycle `8 x ratio²` tronqué (comme AMD) | `src/fsr/jitter.*`, `control.cpp` | conforme |
| Vecteurs de mouvement : caméra seule, reconstruits depuis la profondeur | shader dans `upscaler.cpp` | **écart** |
| Native AA : FSR au début du bloom, sur la scène HDR, recopie dans la scène | `upscaler.cpp` `dispatch()` | conforme |
| Agrandissement : `lodmod.render_scale < 1` réduit **toute** l'image ; FSR agrandit l'image **finale** (après effets et interface) dans l'enveloppe de swap chain | `present/proxy.*`, `upscaler.cpp` `prepare()/upscale()` | **écart majeur, à remplacer** |
| Mip bias `log2(rendu/affichage) - 1`, posé à la création de la swap chain, nul si pas d'agrandissement | `mip_bias.*`, `d3d12_hooks.cpp` | **écart** (AMD : -1 aussi en Native AA) |
| Masque réactif, masque T&C | — | **absents** |
| Génération d'images : swap chain FidelityFX, réglage puis préparation, `CameraInfo`, verrou, fonction d'attente, plein écran sans bordure | `framegen.*`, `proxy.cpp` | conforme sauf interface |
| Interface et génération | — | **écart** : l'interface est interpolée |
| Réglages : menu du jeu (Screen (NAMS) > Anti-Aliasing) + YP devkit, fichier `nams\_internal\nier_fsr.json` relu toutes les 60 images | `menu.*`, `settings/nier_fsr.config.json` | à compléter (§ 3.4) |

Vérificateur d'AMD : `plugins\nier_fsr_debugcheck.flag` (génération ; upscaler en FSR 3.1 seulement,
FSR 4 refuse alors de tourner). Le pilote AMD remplace parfois 3.1 par 4 : vérifier la version dans le
journal (`FSR : contexte créé ... version x`).

## 3. Chantiers

Ordre obligatoire : P0, P1, P2, P3, P4, P5, P6. Chaque phase se termine par : compilation, `ctest` (tous
les tests), essai en jeu si la phase touche le rendu, mise à jour de `notes/`, un commit, et un compte
rendu à l'utilisateur (ce qui marche, ce qui n'est **pas** vérifié, mesures). Ne pas enchaîner une phase
si la précédente n'a pas atteint ses critères.

### P0. Référence avant travaux

1. Adapter `tools/trial/trial.ps1` si besoin et vérifier qu'il tourne (jeu fermé au départ).
2. Mesurer l'état actuel, pour comparer ensuite : `render_scale` 0.75 et 1, FSR 4 et 3.1, génération
   On/Off. Relever : FPS calculées et affichées (`Present :` du journal, overlay), coût FSR (`FSR : coût`),
   captures à l'arrêt, en course et en rotation (`move.py`), finesse (`motion.ps1`).
3. Ajouter les vues de débogage d'AMD, activées par fichiers drapeaux (lus toutes les 60 images) :
   `nier_fsr_upscale_debug.flag` -> `FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW` ;
   `nier_fsr_fg_debug.flag` -> `FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW` ;
   `nier_fsr_fg_tearlines.flag` -> `..._DRAW_DEBUG_TEAR_LINES` ; `nier_fsr_fg_resets.flag` ->
   `..._DRAW_DEBUG_RESET_INDICATORS`.
4. Résultats dans `notes/reference.md`. Commit.

### P1. Inventaire des passes (aucune modification du rendu)

But : savoir, pour **chaque** passe entre la pré-passe et le début du bloom, et pour chaque passe après le
bloom qui lit la profondeur ou les textures de la scène, comment elle adresse l'écran. C'est ce qui décide
si P2 est faisable.

Pour chaque passe (utiliser `frame_graph`, les copies de shaders de `src/capture/shaders.cpp` et un
désassembleur DXBC/DXIL, ex. `dxc -dumpbin`) relever dans `notes/passes.md` :

- cibles (taille, format), viewport et scissor posés par le jeu ;
- textures lues qui ont la taille de l'écran (scène, profondeur `D24S8`, `R32F`, masque d'ombres, vitesse) ;
- **comment le shader calcule ses coordonnées** : à partir de `SV_Position` (pixels) ou d'un `TEXCOORD`
  interpolé sur un triangle plein écran (0..1), et s'il lit une taille d'écran dans ses constantes ;
- s'il travaille à une fraction de la résolution (demi-résolution, 1280x720 pour 2560x1440).

Classer chaque passe :

| Classe | Définition | Traitement en P2 |
|---|---|---|
| G | géométrie 3D (pré-passe, scène, transparents, vitesse) | viewport et scissor réduits + jitter |
| S | plein écran qui lit par `SV_Position` | viewport et scissor réduits, rien d'autre |
| U | plein écran qui lit par UV 0..1, ou taille d'écran dans les constantes | correction des UV / constantes nécessaire |
| I | indépendant de l'écran (atlas d'ombres, etc.) | rien |
| A | après FSR | rien, sauf s'il lit la profondeur (voir P2.5) |

**Point d'arrêt** : s'il existe des passes U qu'on ne sait pas corriger proprement (constante introuvable,
shader impossible à remplacer), s'arrêter, décrire le problème à l'utilisateur et lui proposer de garder
l'agrandissement actuel pour ces cas. Ne pas bricoler une correction approximative.

Commit des notes.

### P2. Agrandissement conforme : rendu réduit dans les cibles pleine taille, FSR avant le bloom

Principe (« résolution dynamique ») : `lodmod.render_scale` reste à **1.0**. Les cibles du jeu gardent la
taille de l'écran ; le plugin restreint le rendu de la scène au coin supérieur gauche, de taille
`rendu = affichage / ratio`. Au début du bloom, FSR lit cette zone et écrit une image pleine taille, qui
remplace la scène. Bloom, profondeur de champ, tone mapping et interface tournent ensuite en pleine
résolution, comme AMD le demande. Native AA = cas particulier ratio 1.

1. **Modes** : noms et ratios d'AMD (`super-resolution-upscaler.md`, « Scaling modes ») : Native AA 1.0,
   Quality 1.5, Balanced 1.7, Performance 2.0, Ultra Performance 3.0. Taille de rendu obtenue par
   `ffxQueryDescUpscaleGetRenderResolutionFromQualityMode` (avec la même surcharge de version que le
   contexte). Pas de ratio personnalisé.
2. **Réduction** : dans les hooks existants (`RSSetViewports`, `RSSetScissorRects`, `OMSetRenderTargets`,
   `jitter::on_targets`), pour les passes G et S de P1 : viewport et scissor ramenés à la zone de rendu
   (et à la même fraction pour les passes en demi-résolution), plus le jitter pour G. Corrections des
   passes U selon P1. La réduction s'arrête au point FSR. Les copies (`CopyTextureRegion`,
   `CopyResource`) de textures de scène : vérifier qu'elles restent correctes (elles copient tout).
3. **Effacements** : `ClearRenderTargetView`/`ClearDepthStencilView` restent pleine taille (sans risque).
4. **FSR** (`upscaler.cpp`) : un seul chemin pour Native AA et agrandissement, au début du bloom, sur la
   scène HDR : drapeaux `FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE`,
   `renderSize` = zone de rendu, `upscaleSize` = taille de la scène, `maxRenderSize` = taille de la scène
   (pour changer de mode sans recréer le contexte), `maxUpscaleSize` = taille de la scène. Entrées lues
   dans le coin supérieur gauche (FSR le fait nativement quand `renderSize` < taille des ressources).
   Sortie : texture du plugin, recopiée dans la scène. `reset = true` à chaque changement de mode.
   Les mouvements (shader actuel) sont calculés sur la zone de rendu, avec `size` = zone de rendu.
5. **Profondeur pour la suite** : si P1 montre que des passes A lisent `D24S8` ou `R32F` (profondeur de
   champ, brouillard…), agrandir ces profondeurs juste après FSR : shader plein écran qui écrit
   `SV_Depth` (et `R32F` en cible couleur), échantillonnage **au plus proche** (jamais filtré). Le stencil
   ne peut pas être agrandi ainsi : si une passe A lit le stencil, c'est un point d'arrêt (§ P1).
6. **Supprimer l'ancien chemin** : `fsr::prepare()` / `fsr::upscale()` sur l'image finale et
   l'agrandissement de `present/proxy.cpp` (`upscale_current`, tampons intermédiaires). L'enveloppe ne
   sert plus qu'à la génération d'images (plein écran sans bordure). Si `lodmod.render_scale != 1` au
   démarrage : FSR ne fait rien, message dans le journal et dans l'aide du menu (« mettre Render scale à
   1x ») — ne pas modifier `lodmod.toml` soi-même.
7. **Mip bias** (formule AMD, **aussi en Native AA** : -1) : `log2(rendu / affichage) - 1`. Les samplers
   sont créés au démarrage : le biais suit le mode **lu au démarrage** ; un changement de mode en jeu
   s'applique tout de suite au rendu et au biais au prochain lancement (l'écrire dans l'aide du menu).
   Garder le filtre actuel (samplers `WRAP` linéaires/anisotropes).
8. **Jitter** : phases `ffxQueryDescUpscaleGetJitterPhaseCount` (rendu, affichage) et décalage
   `ffxQueryDescUpscaleGetJitterOffset` (ou leur équivalent déjà vérifié identique, `jitter.cpp`).
   En Native AA : 8 phases.
9. **Menu et YP devkit** (§ 3.4) : réglage « FSR mode ». L'ancienne ligne « Render scale » de NAMS est
   retirée de notre page.

Critères de réussite (en jeu, chaque mode, FSR 3.1 **et** FSR 4) :
- aucune image décalée, étirée ou coupée (bords droit et bas compris), interface nette à la résolution de
  l'écran ;
- vérificateur AMD (FSR 3.1) : **aucun** avertissement ; vue de débogage d'AMD cohérente (mouvements,
  disocclusions) ;
- vues fixes et en mouvement comparées à P0 : au moins aussi nettes ; ombres, occlusion, profondeur de
  champ et lueurs à la bonne place ;
- FPS et coût relevés pour chaque mode et comparés à P0 (`render_scale` 0.75) ; une perte > 10 % à
  qualité comparable est signalée à l'utilisateur avec son explication ;
- 6 réductions Alt+Tab sans blocage, fermeture propre, pas de crashdump nouveau.

### P3. Masque réactif (effets transparents)

AMD : « it is strongly encouraged that applications provide a reactive mask » ; outil fourni :
`ffxDispatchDescUpscaleGenerateReactiveMask` (`FFX_API_DISPATCH_DESC_TYPE_UPSCALE_GENERATEREACTIVEMASK`).

1. Repérer le début des transparents sur la scène : premier dessin, après les opaques, avec un pipeline
   dont le blend est activé sur la cible scène. Suivre `CreateGraphicsPipelineState` (état de blend par
   pipeline) et `SetPipelineState`. Confirmer dans `notes/passes.md`.
2. À ce moment, copier la zone de rendu de la scène dans `colorOpaqueOnly` (texture du plugin, même
   format). Au point FSR, `colorPreUpscale` = la scène.
3. Lancer la génération du masque dans `outReactive` (`R8_UNORM`, taille de rendu max), avec les valeurs
   de l'exemple d'AMD (`scale`, `cutoffThreshold`, `binaryValue`, `flags`), puis le passer dans
   `reactive` du dispatch FSR. Valeur max conseillée par AMD : environ 0,9.
4. Masque T&C (`transparencyAndComposition`) : optionnel chez AMD. L'utiliser seulement si P1 a trouvé des
   textures animées ou des réflexions identifiables ; sinon le laisser vide et l'écrire dans les notes.

Critères : traînées réduites sur étincelles, fumée, effets d'attaque (captures en combat ou sur effets
visibles au camp), coût ajouté mesuré, vérificateur AMD sans avertissement.

### P4. Mouvements des objets

AMD : « all opaque, alpha-tested and alpha-blended objects should write their motion vectors ».
Le jeu ne calcule la vitesse des objets (`RGBA8` 1280x720, neutre ≈ 127/128, R et G seulement, objet
seul sans la caméra) **que si son option `Blur` est activée**. L'utilisateur l'a coupée parce que le flou
du jeu rendait l'image floue : il ne doit pas réapparaître.

1. Vérifier si l'option `Blur` du jeu commande seulement le flou de mouvement (et pas la profondeur de
   champ). Chercher s'il est possible de faire exécuter la passe de vitesse **sans** l'option ; sinon,
   l'option devient requise et le plugin l'explique dans l'aide du menu.
2. Trouver le dessin qui applique le flou de mouvement (il lit la vitesse et écrit la scène) et le
   neutraliser (ne pas l'exécuter). Vérifier visuellement qu'aucun flou de mouvement ne reste.
3. Décoder la vitesse : échelle et signe par calibration, comme `tools/check_reprojection.py` (2B qui
   court, caméra immobile ; minimiser l'écart de couleur entre l'image précédente déplacée et l'image
   courante). Écrire la formule dans `notes/rendu.md`.
4. Dans le shader des mouvements : `mouvement = caméra + objet`, objet lu par échantillonnage bilinéaire
   dans la vitesse (zone réduite selon le mode en P2), converti en pixels de rendu. La vitesse est en
   demi-résolution : c'est la donnée du jeu, l'écrire comme limite dans les notes.
5. La génération d'images reçoit les mêmes mouvements (préparation).

Critères : en course et en combat, moins de doublons et de traînées sur 2B et les ennemis (captures avec
images générées seules), vue de débogage d'AMD cohérente, pas de flou de mouvement visible.

### P5. Génération d'images : interface et points restants

1. **Interface** (méthode 3 d'AMD, `HUDLessColor`) : repérer le premier dessin de l'interface sur l'image
   finale (comparer une image de jeu et une image de menu avec `frame_graph`). Copier l'image finale juste
   avant ce dessin dans une texture du plugin (taille d'affichage, format de la swap chain) et la donner
   dans `ffxConfigureDescFrameGeneration::HUDLessColor` à chaque image. Si son format diffère,
   `ffxCreateContextDescFrameGenerationHudless` à la création. `allowAsyncWorkloads = false` (pas de double
   tampon nécessaire, cf. « Resource Lifetime »).
2. **Arrêt** dans l'ordre d'AMD (`combined.md`, « Shutdown ») : génération coupée, `presentCallback` et
   `HUDLessColor` vides, puis destruction des contextes.
3. **Asynchrone** : AMD conseille de mesurer avant d'activer. Mesurer `allowAsyncWorkloads = true`
   (contexte créé avec `FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT`, HUDLess alors double tampon) ;
   garder la meilleure, noter le résultat.
4. **Cadence** : AMD demande un rendu « légèrement sous la moitié » de la fréquence d'affichage. Ne rien
   imposer ; mesurer et indiquer à l'utilisateur la limite d'images de NAMS à choisir pour son écran.
5. Changement de mode d'écran du jeu (fenêtré / plein écran) avec génération : vérifier, corriger.

Critères : textes et jauges nets sur les images générées seules (`nier_fsr_fgonly.flag`), Alt+Tab 6/6,
vérificateur AMD sans avertissement.

### P6. Audit final

Reprendre la liste de contrôle de `combined.md` (« Quick start checklist ») et chaque tableau d'entrées de
`super-resolution-upscaler.md` ; pour chaque ligne : conforme, ou écart justifié. Résultat dans
`notes/conformite_amd.md`. Mesures finales par mode (FPS calculées/affichées, coût, latence ressentie
demandée à l'utilisateur). Retirer les drapeaux et diagnostics inutiles, garder ceux de débogage AMD.

## 3.4. Réglages (menu du jeu et YP devkit)

Fichier partagé : `<jeu>\nams\_internal\nier_fsr.json` (NAMS n'écrit que les valeurs réglées ; une valeur
absente = valeur par défaut). Les deux interfaces doivent rester d'accord.

| Clé | Libellé | Valeurs | Défaut | Effet |
|---|---|---|---|---|
| `fsr` | FSR | bool | true | immédiat |
| `upscaler` | FSR version | `"4"`, `"3.1"` | `"4"` | immédiat (nouveau contexte, historique remis à zéro) |
| `mode` | FSR mode | `"native"`, `"quality"`, `"balanced"`, `"performance"`, `"ultra_performance"` (libellés AMD : Native AA, Quality, Balanced, Performance, Ultra Performance) | `"quality"` | immédiat ; netteté des textures au prochain lancement |
| `sharpness` | FSR sharpness | `"0"`…`"100"` par 25 | `"50"` | immédiat |
| `frame_generation` | Frame generation | bool | false | activer : au prochain lancement |

Mettre à jour `settings/nier_fsr.config.json`, `src/menu/menu.cpp` (lignes, libellés, aide en anglais et
en français), `tests/menu_test.cpp`, et valider avec `NAMS.exe config schema` / `validate` (jeu fermé).

## 4. Points d'arrêt et compte rendu

S'arrêter et demander à l'utilisateur (en français simple, avec les options et une recommandation) si :
- une passe ne peut pas être adaptée proprement (P1, P2.5) ;
- la vitesse des objets ne peut être obtenue qu'en réactivant un flou visible (P4) ;
- une phase coûte plus de 10 % de FPS sans gain visible ;
- un plantage ou un blocage n'est pas compris après une analyse des piles.

Ne jamais présenter une fonction comme « marche » sans l'avoir vérifiée en jeu ; dire clairement ce qui
n'a pas été testé (combat, cinématiques, autres zones).
