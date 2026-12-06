# Inventaire des passes (P1 de `SPEC_AMD.md`)

Relevé du 2026-12-06 : camp de la Résistance, écran 2560x1440, `render_scale = 1`, génération d'images
coupée ; trois points de vue (arrêt, après rotation, en courant), 129 shaders. Aucun rendu n'est modifié par
l'outil. Fichiers bruts (non versionnés) : `tools/trial/out/p1c/`.

## Refaire un relevé

`tools/trial/trial.ps1 -Name <nom> -Scale 1 -Inventory`, puis `python -I tools/passes.py tools/trial/out/<nom> 1`
(liste des passes) ou `... coords` (origine des coordonnées de chaque lecture). L'inventaire ne s'active que si
`nier_fsr_inventory.flag` existe **au lancement** du jeu.

## Ce qui n'a PAS été vu

Ces passes n'existent pas dans le relevé ; **rien n'est établi pour elles** :

- vitesse (flou de mouvement du jeu, aucune cible `RGBA8` de vitesse ici), profondeur de champ,
  anticrénelage du jeu (aucune passe SMAA/FXAA) ;
- cinématiques, menus, autres lieux (eau, écrans dans le décor : les textures 1280x720 `T146`, `T147`, `T149`
  sont lues par des matériaux mais pas dessinées pendant le relevé) ;
- les réglages graphiques du jeu au moment du relevé (non relus à l'écran).

## Comment le jeu adresse l'écran

- **`g_TargetUvParam`** (constante `b12` des shaders) = `(0,5/L ; 0,5/H ; L ; H)`, L×H = taille de la zone
  dessinée. Un tampon de 256 octets **en mémoire de la carte**, un par taille, adresse stable d'un relevé à
  l'autre, rempli par `CopyBufferRegion`. Fréquence de cette copie : non mesurée.
- Les matériaux de la scène lisent les textures d'écran à `SV_Position / g_TargetUvParam.zw`.
- Les passes plein écran lisent au `TEXCOORD0` (0..1) fourni par les sommets (vertex shaders `3b0abf28` et
  `a964d347`, qui le recopient tel quel).
- Le scissor du jeu est « sans limite » (0,0–16384,16384) partout, sauf l'UI : P2 devra poser le sien.
- Aucune cible multi-échantillonnée. Deux command lists (la seconde porte presque toute l'image).

## Classement

| | Signification | Pour P2 (zone réduite dans des cibles pleine taille) |
|---|---|---|
| G | géométrie 3D | viewport et scissor réduits + jitter |
| S | lit par `SV_Position` / taille de la cible | viewport et scissor réduits, **rien d'autre** (le pixel lu reste le même) |
| U1 | lit au `TEXCOORD0`, sans calcul de position | multiplier les UV de lecture par l'échelle |
| U2 | lit au `TEXCOORD0` **et** en déduit une position 3D | deux jeux d'UV : lecture réduite, position inchangée |
| U3 | calcul (compute) qui déduit une position de la taille d'écran | constante ou shader à remplacer |
| I | indépendant de l'écran | rien |
| A | à partir du bloom (après FSR) | rien |

« S » est déduit du code des shaders ; **il n'a pas été essayé en jeu avec une zone réduite**.

## Passes, dans l'ordre de l'image

Tailles relevées : cibles 2560x1440 sauf mention ; viewport égal à la taille de la cible (de la zone pour les
mips). Entre parenthèses : empreinte du pixel ou compute shader.

| Passe | Lit (taille d'écran) | Classe |
|---|---|---|
| Particules sur le GPU (compute) | rien d'écran (descripteurs restés branchés) | I |
| Effet 256x256 `RGBA16F` | – | I |
| Pré-passe `R32F` + `D24S8` | – ; tramage `ff7bd478` calculé depuis la position à l'écran (motif seulement) | G |
| Tri des lumières par tuiles, compute (`3d6ebaa8`) | profondeur `R32F` | **U3** |
| Choix des sondes de reflet par pixel, compute (`11e63974`) | profondeur `R32F` | **U3** |
| Atlas d'ombres 8192² (4 quarts) | – | I |
| Masque d'ombres `RGBA8` (`ca178a58`, DXIL) | profondeur (au `TEXCOORD0`), atlas ; rayon de vue en `TEXCOORD1` | **U2** (UV et rayon séparés : seul le vertex shader serait à changer) |
| Table 1024x1 des particules | – | I |
| Carte d'ombre réduite 4096² (`9a6a74ea`) | atlas seul | I |
| Diffusion dans l'air (`e82de664`) → `R11G11B10F` | profondeur, au `TEXCOORD0` | **U2** |
| Réduction de la profondeur 1280x720 (`31742814`) | copie de la profondeur | U1 |
| Mips de cette profondeur (`c8f21080`, 5 passes) | niveau précédent | U1 |
| Occlusion ambiante 1280x720 (`a6a0b6a1`) | profondeur réduite | **U2** |
| Flous de l'occlusion (`8e613194`, 3 passes) | occlusion | U1 |
| Agrandissement de l'occlusion → `R8` (`229651a1`) | occlusion 1280x720, profondeur | U1 |
| Éclairage à part, probablement la peau (`c6511a99`) | masque d'ombres, occlusion | G + S |
| Flou de cet éclairage, 2 sens (`c33cefcf`, `bb0283bd`) | couleur, profondeur | **U2** |
| Mélange de ce flou (`006932cb`) | couleur | U1 |
| Scène opaque (≈ 20 shaders) | masque d'ombres, occlusion, résultat de cet éclairage (`6e0bc4b7`) | G + S |
| 22 dessins avec mélange, profondeur écrite (matériaux) | idem | G + S |
| Diffusion : 2 flous + composition (`0eaa8d95`, `fbea3d8b`, `949b272a`) | diffusion, profondeur | U1 |
| Brouillard/volumes (`be598b2e`, `54291010`) | profondeur par `SV_Position` | G + S |
| Copie de la scène au milieu (`5dd069a9`) → `T157` | scène, au `TEXCOORD0` | U1 |
| Transparents et particules (≈ 20 shaders) | copie de la scène, profondeur, diffusion, par `SV_Position` | G + S |
| Réduction de luminosité 1920x1080 → 100x56, flous du bloom | scène **après** l'emplacement de FSR | A |
| Exposition, compute (`f027bb3c`) | image 100x56 | A |
| Composition scène + bloom (`43643d37`) | scène, bloom | A |
| Netteté du jeu, compute CAS (`d61ae07f`) | image composée | A |
| UI (4 dessins, scissor plein écran), puis back buffer | – | A |

Copies de textures d'écran pendant l'image : profondeur linéaire → `T150` (avant la réduction), profondeur
`D24S8` → `T173`, scène → `T157` (passe de copie ci-dessus). Les copies entières restent valables avec une zone
réduite.

Aucune passe après le bloom ne lit la profondeur **dans ce relevé** : l'agrandissement de la profondeur de P2.5
ne serait pas nécessaire ici (à revoir avec la profondeur de champ).

## Faisabilité de P2

Aucune constante introuvable. À modifier :

- **U1** : 9 pixel shaders, une seule correction (UV × échelle). À première vue faisable en remplaçant le
  vertex shader plein écran pour ces passes (non essayé).
- **U2** : 5 passes. Masque d'ombres : vertex shader seul. Les 4 autres (`e82de664`, `a6a0b6a1`, `c33cefcf`,
  `bb0283bd`) ont besoin de deux UV différentes **dans le pixel shader** : il faut les réécrire ou retoucher leur
  code compilé. **Aucune des deux méthodes n'a été essayée.**
- **U3** : `3d6ebaa8` lit la taille dans `g_TargetUvParam.zw` et indexe ses tuiles avec une autre constante :
  donner la taille de la zone à ce seul calcul suffit. `11e63974` utilise `g_TexSizeParam.x` à la fois pour la
  position et pour ranger ses résultats (relus par les matériaux) : le shader est à réécrire.
- Risque commun : les flous lisent un peu au-delà du bord de la zone, dans des pixels jamais dessinés.

## Pour les phases suivantes

- P3 (masque réactif) : le premier dessin avec mélange sur la scène est dans les « 22 dessins avec mélange,
  profondeur écrite », **avant** la composition de la diffusion et la copie de la scène. Les vrais transparents
  commencent après la copie (`5dd069a9`).
- P4 (vecteurs d'objets) : passe de vitesse non observée (voir plus haut).
- P5 (image sans UI) : UI = 4 dessins avec mélange dans la sortie de CAS, seuls à poser un scissor plein écran.

## Essai préalable à P2 : remplacement d'un shader du jeu (2026-12-06)

Cible : le flou `c33cefcf` (classe U2). Retouche : les lectures de texture au `TEXCOORD0` (`v1`) utilisent
`v1 × échelle` ; la ligne qui recalcule la position 3D garde `v1`. Code : `src/capture/shader_patch.cpp` (et
`tools/dxbc/` en Python, qui donne exactement les mêmes octets). Activation : fichier
`nier_fsr_p2test.flag` (contenu = échelle) présent **au lancement** ; `nier_fsr_p2on.flag` lie la version
retouchée à la place de l'originale, en direct. Sans ces fichiers, rien ne change.

**Établi**
- L'empreinte DXBC recalculée est exacte pour les 127 shaders classiques du jeu, et la réécriture sans
  modification redonne les mêmes octets.
- Direct3D 12 accepte le shader retouché ; le jeu tourne (111 à 112 FPS comme sans), sans blocage ni défaut
  visible, échelles 1 et 0,5, version retouchée liée en direct (2 lancements).
- Hors jeu, `tests/shader_patch_gpu_test.cpp` (à lancer à la main avec le `.cso` du jeu, non versionné) fait
  tourner l'original et le retouché sur les mêmes textures et constantes : à l'échelle 1, **0 pixel différent
  sur 4096** ; à l'échelle 0,5, 4095 pixels différents (la retouche agit).

**Non établi**
- L'identité **dans le jeu** : la caméra dérive et 2B s'anime, même dans un seul lancement (deux images « sans »
  à 3 s d'écart diffèrent sur 89 % des pixels) ; les captures du jeu ne peuvent pas servir de preuve ici.
- Que la lecture à `v1 × échelle` donne le bon résultat dans une chaîne complète à zone réduite (rien d'autre
  n'était réduit pendant l'essai).
- Les quatre autres passes U2 (`e82de664`, `a6a0b6a1`, `bb0283bd`, masque d'ombres en DXIL) : seul ce flou a
  été retouché. Les shaders DXIL ne sont pas pris en charge par l'outil.
- Le risque de lecture au-delà du bord de la zone.

## P2, étape 1 : zone réduite + FSR sur cette zone (2026-12-06)

Code : `src/fsr/region.*` (réduction des viewports et scissors des passes dont la cible est de la taille de
l'écran divisée par 2^k, de la pré-passe de profondeur jusqu'au bloom), `control.cpp` et `upscaler.cpp` (FSR
lit la zone `renderSize`, écrit `upscaleSize` = scène). Activation d'essai : `nier_fsr_p2.flag` (contenu =
ratio) au lancement, `lodmod render_scale = 1`. Test hors jeu : `tests/region_test.cpp`.

**Vu en jeu** (`tools/trial/trial.ps1 -Name p2r_2 -Scale 1.0 -Region 2`, FSR 4, génération coupée, camp) :
- l'image est entière, à la bonne place, ni décalée ni étirée ; pas de blocage ; FSR coûte 2,3 ms ;
- 143 FPS (contre 111 à 1,0 sans réduction, mêmes réglages) ;
- **défaut attendu** : un rectangle plus sombre dans le quart supérieur gauche de l'écran, avec une bande
  horizontale à mi-hauteur : les passes de classe U (masque d'ombres, occlusion, flous…) lisent encore l'écran
  avec des coordonnées 0..1 non corrigées.

**Non vu** : autres ratios, FSR 3.1, génération d'images, mouvement, autres lieux, menu, réglages, mip bias.
Les corrections U1/U2/U3 restent à faire, une passe à la fois.

## P2, étape 2 : passes corrigées une à une, rectangle sombre éliminé (2026-12-06)

Essais en jeu au ratio 2 (FSR 4, génération coupée, camp de la Résistance), un seul lieu.

- Les 11 passes simples (lectures d'écran, flous de peau) lisent la zone réduite par une version du pixel shader choisie à chaque dessin (`list_state::choose_pipeline`) : le rectangle sombre du quart haut-gauche reste.
- Masque d'ombres (`c23e3f4c` VS, DXIL) : VS refait et précompilé en DXIL (`tools/dxbc/make_shadow_vs.py`, ratios 1,5 / 1,7 / 2 / 3 / 4). Un VS en SM 5 est refusé par D3D12 (0x80070057) avec un PS DXIL. Le rectangle reste.
- Occlusion ambiante (`a6a0b6a1`) : lectures au UV réduit, constantes « ×2 » de la conversion UV vers -1..1 divisées par l'échelle, tests de bord « ≤ 1 » comparés à l'échelle (`scale_input_uv(..., fit_screen)`). Le rectangle reste.
- Recherche par élimination (`trial.ps1 -Skip`, `nier_fsr_p2skip.txt`, luminance par quart d'écran) : en ignorant le brouillard `e82de664`, ou la diffusion, le quart haut-gauche passe de 83 à 95 et le haut-droit de 137 à 111. Cause : le brouillard lisait la profondeur en UV non réduit ; seul le quart haut-gauche de la zone tombait sur de la vraie profondeur.
- Brouillard volumétrique (`e82de664`) corrigé de la même façon que l'occlusion (immédiats scalaires ±2 compris) : **le rectangle a disparu** (capture p2r_2g, 144 FPS).

Non vérifié : autres ratios, FSR 3.1, génération d'images, mouvement, autres lieux, passes de calcul `3d6ebaa8` / `11e63974` (pas corrigées, pas d'effet visible dans le camp), bords de la zone, réglage du menu, vérificateur d'AMD.

## P2, étape 3 : autres ratios et FSR 3.1 (2026-12-06)

Camp de la Résistance, 2560x1440, génération d'images coupée, zone réduite, un lancement par ligne, 10 s à l'arrêt. Référence : 111 FPS en natif avec les mêmes réglages.

| ratio | FSR | FPS | coût FSR | captures |
|---|---|---|---|---|
| 1,5 | 4 | 137 | 2,41 ms | p2r_15 |
| 1,7 | 4 | 142 | 2,36 ms | p2r_17 |
| 2,0 | 4 | 144 | 2,33 ms | p2r_2g |
| 3,0 | 4 | 155 | 2,27 ms | p2r_3 |
| 2,0 | 3.1 | 192 | 0,63 ms | p2r_2_fsr31 |

Aucun plantage, image entière et en place, plus de zone sombre, sauvegardes et réglages identiques à chaque lancement. Constat : le coût de FSR 4 (≈2,3 ms) varie peu avec le ratio, FSR 3.1 coûte environ quatre fois moins.

Non vérifié : mouvement et netteté en déplacement, autres lieux, génération d'images, bords de la zone, comparaison fine d'image avec P0 (une seule capture fixe par ligne).

## P2, étape 4 : réglage « FSR mode » (2026-12-06)

- `nier_fsr.json` : clé `mode` (`off`, `native`, `quality`, `balanced`, `performance`, `ultra`), ajoutée au descripteur du launcher (`settings/nier_fsr.config.json`, redémarrage requis) et au menu de NAMS (5e ligne, liste de 6 choix, défaut Off). Lue au lancement (`read_region_flag`), le fichier d'essai `nier_fsr_p2.flag` garde la priorité.
- Ratios : Native AA 1,0 / Quality 1,5 / Balanced 1,7 / Performance 2,0 / Ultra Performance 3,0 (`region::ratio_for_mode`), identiques à `ffxQueryDescUpscaleGetUpscaleRatioFromQualityMode` (vérifié dans `upscaler_test`, qui interroge la vraie bibliothèque).
- Décalage de mipmap : `-log2(ratio) - 1`, y compris en Native AA (-1) : -1,00 / -1,58 / -2,00 vus dans le journal.
- Off : comportement d'avant (échelle de rendu de NAMS). Un mode avec l'échelle de rendu de NAMS différente de 1 est ignoré et journalisé (« FSR mode ignoré »), les deux réductions ne se cumulent pas.
- Essais en jeu (`trial.ps1 -Mode`) : Quality 138 FPS (coût FSR 2,39 ms), Performance 145 FPS (2,35 ms), Native AA 111 FPS (2,63 ms). Image entière et en place, sauvegardes identiques, réglages restaurés.

Non vérifié : la ligne du menu de NAMS en jeu (seulement `menu_test` sur le vrai NAMS.exe), le launcher YP réel, le cas « échelle de rendu de NAMS ≠ 1 avec un mode » en jeu, Balanced et Ultra Performance en jeu, le changement de mode sans redémarrage.

## P2, étape 5 : l'ancien chemin d'agrandissement est retiré (2026-12-06)

Retiré : `fsr::prepare` / `fsr::upscale` (et leur contexte d'agrandissement), l'agrandissement par étirement ou FSR dans `present/proxy` (`display_size`, `candidate`, `active`, `follow_window`, shader d'étirement), `present/frame_dump`, l'option `-Dump` de `trial.ps1`. `proxy` reste une enveloppe de swap chain qui copie (génération d'images). Avec une échelle de rendu de NAMS inférieure à 1, NAMS étire lui-même l'image (plus de FSR) ; un mode FSR est alors ignoré et journalisé.

Hors jeu : build propre, 16 tests (proxy_test réécrit : enveloppe, copie, redimensionnement). Non vérifié en jeu au moment de l'écriture : échelle de rendu de NAMS < 1 sans mode, avec un mode (garde-fou), génération d'images avec un mode.

## P2, étape 5 (suite) : essais après retrait, vérificateur d'AMD (2026-12-06)

Après le retrait de l'ancien chemin (camp, 2560x1440) : échelle NAMS 0,75 sans mode 161 FPS ; avec Quality, mode ignoré (journalisé) 158 FPS ; échelle 1, Quality, génération d'images 111 FPS (non interprété : à comparer à P0).
Vérificateur d'AMD, FSR 3.1.4, échelle 1 : Quality 171 FPS (FSR 0,95 ms), Performance 189 FPS (0,75 ms), Quality + génération 133 FPS (1,07 ms) : aucun avertissement ni erreur. Un 4e lancement confirme par le journal « FSR : vérificateur AMD activé » (nouvelle ligne) : même résultat, aucun avertissement.
Non vérifié : vue de débogage d'AMD, passes de calcul `3d6ebaa8` / `11e63974`, Balanced et Ultra Performance, FSR 4 avec vérificateur (refuse de tourner).

## P2, vue de débogage d'AMD (2026-12-06)

FSR 3.1.4, Quality, échelle 1, camp : `p2d_upscale_debug*.png` (à l'arrêt, en marchant). La vue (grille 3x3) s'affiche, sans « vue de débogage refusée » ni avertissement dans le journal. À l'arrêt le panneau de mouvement est quasi noir ; en marche, il dessine les contours des objets et la silhouette de 2B ; le panneau de profondeur montre la scène et 2B à la bonne place. Les panneaux ne sont pas étiquetés d'après la documentation d'AMD : lecture qualitative seulement. La capture en rotation n'a pas été regardée. `trial.ps1 -Views` prend maintenant aussi la vue en marche et en rotation.

## P2, Alt+Tab ×6 (2026-12-06)

Échelle 1, camp : FSR 3.1.4 Quality (ratio 1,5) puis FSR 4.1.2 Performance (ratio 2) avec génération d'images : 6 réductions / rétablissements chacun, aucun blocage (`IsHungAppWindow` faux à chaque cycle), pas de piles relevées, sauvegardes identiques, réglages restaurés. Le dernier crashdump (03:12) est antérieur aux essais. Non vérifié : image correcte après chaque rétablissement (pas de capture), fermeture propre du jeu (fermé par le script), autres modes.

## P2, comparaison avec P0 (2026-12-06)

Série `tools/trial/p2_compare.ps1` : échelle NAMS 1, mode FSR du plugin, camp, 2560x1440, à l'arrêt, 12 lancements, aucun incident, sauvegardes identiques. FPS = lignes `Present :` (calculées, comme `reference.md`). P0 = `render_scale` 0,75 (ratio 1,33) ou 1.

| FSR | mode (ratio) | FPS P2 | coût FSR P2 | finesse | référence P0 |
|---|---|---|---|---|---|
| 4 | Native AA (1,0) | 113 | 2,64 ms | 22,58 | échelle 1 : 110 FPS, 2,63 ms, 20,49 |
| 4 | Quality (1,5) | 136 | 2,41 ms | 19,84 | échelle 0,75 : 125 FPS, 2,49 ms, 22,35 |
| 4 | Balanced (1,7) | 141 | 2,37 ms | 19,26 | |
| 4 | Performance (2,0) | 146 | 2,32 ms | 18,20 | |
| 4 | Ultra Performance (3,0) | 154 | 2,28 ms | 13,58 | |
| 3.1 | Native AA (1,0) | 126 | 1,65 ms | 22,25 | échelle 1 : 125 FPS, 1,64 ms, 26,66 |
| 3.1 | Quality (1,5) | 171 | 0,94 ms | 21,23 | échelle 0,75 : 171 FPS, 1,01 ms, 23,34 |
| 3.1 | Balanced (1,7) | 180 | 0,84 ms | 13,74 | |
| 3.1 | Performance (2,0) | 190 | 0,75 ms | 14,85 | |
| 3.1 | Ultra Performance (3,0) | 204 | 0,63 ms | 9,45 | |
| 4 + génération | Quality | 111 calculées | 2,55 ms | 19,89 | échelle 0,75 : 111, 2,65 ms, 22,23 |
| 3.1 + génération | Quality | 132 calculées | 1,06 ms | 21,64 | échelle 0,75 : 132, 1,09 ms, 15,17 (voir reference.md) |

Lecture : aucune perte de FPS supérieure à 10 % par rapport à P0 ; Native AA égale ou un peu au-dessus. À Quality (ratio 1,5, plus bas que les 1,33 de P0) FSR 4 gagne 9 %, FSR 3.1 est à égalité, malgré 21 % de pixels rendus en moins : le gain attendu n'apparaît pas pleinement (cause non cherchée : cibles pleine taille, passes pas encore réduites, limite CPU ?). Finesse : 9 à 11 % plus basse à Quality qu'à 0,75 d'après les captures, ce qui est cohérent avec un rendu plus petit ; les chutes de FSR 3.1 Balanced (13,74) et Performance (14,85), plus fortes que celles de FSR 4, ne sont pas expliquées (une capture par ligne, 2B et la caméra bougent un peu).
Non vérifié : mouvement (captures `_rotation.png` non regardées), netteté « au moins aussi bonne » que P0 à ratio égal (aucun mode à 1,33), autres lieux, bords de la zone, passes de calcul `3d6ebaa8` / `11e63974`, passes après le bloom.

Captures regardées après la série (`p2c_fsr4_quality_fgoff_rotation.png`, `p0_s075_fsr4_fgoff_rotation.png`, `p2c_fsr31_balanced_fgoff.png`) : images entières, sans zone sombre, bande ni décalage ; ombres, lueurs et brume à leur place. Les deux rotations ne montrent pas exactement le même point de vue (la caméra n'est pas au même angle), donc pas de comparaison de netteté pixel à pixel. Sur la capture FSR 3.1 Balanced, 2B est en pleine animation (pose différente de la capture Quality) : la chute de « finesse » 13,7 n'est donc pas forcément due au mode. Les captures de rotation des autres modes, les autres points de vue et le mouvement continu ne sont pas regardés.

## P2, recherche du gain manquant à Quality (2026-12-06)

Constat : FSR 3.1 à Quality (ratio 1,5, 171 FPS) ne fait pas mieux que P0 à 0,75 (171 FPS) malgré 21 % de pixels en moins. Ajustement du temps de scène (image moins coût FSR) selon le ratio, FSR 3.1 : une part fixe d'environ 4,0 ms et une part qui suit les pixels d'environ 2,3 ms, contre environ 2,9 ms et 3,4 ms pour P0 : la zone réduite garde environ 1,1 ms de travail plein écran en plus. Hypothèse testée : les passes de calcul non corrigées (`3d6ebaa8`, `11e63974`) travaillent sur tout l'écran. Méthode : `trial.ps1 -Skip` (FPS d'une fenêtre de 10 s par ensemble ignoré), FSR 3.1, camp, échelle 1.

| Ignoré | Quality (FPS) | Native AA (FPS) |
|---|---|---|
| rien | 172,0 | 126,5 |
| `3d6ebaa8` | 169,2 | 127,2 |
| `11e63974` | 188,5 | 132,7 |
| les deux | 162,9 (anormal) | 139,7 |

Lecture : `11e63974` coûte environ 0,5 ms à Quality et environ 0,36 ms en Native AA : en zone réduite il coûte plus qu'en plein écran, signe qu'il travaille encore sur tout l'écran (ou pire). `3d6ebaa8` ne montre aucun effet mesurable. Cela explique au plus la moitié de l'écart (≈ 0,5 ms sur ≈ 1,1 ms). La ligne « les deux » à Quality (162,9, plus bas que la référence) contredit les autres : bruit ou effet que je n'explique pas, une seule mesure par ensemble.
Non vérifié : le reste de l'écart (nettoyages de cibles pleine taille ? passes dont le viewport n'est pas réduit ?), gain réel après correction de `11e63974` (pas faite).

## P2, temps GPU par passe (2026-12-06)

Nouvel outil `src/capture/passtime.*` + `trial.ps1 -Passtime` : pendant la première image d'un relevé d'inventaire, un horodatage GPU à chaque changement de cibles ou de shader ; durée de chaque segment additionnée par étiquette dans `nier_fsr_passtime_N.txt`. Première version : blocage du jeu au relevé (je lisais les horodatages en gardant le verrou des listes que `execute_hook` reprend) ; corrigée, vérifiée sur 2 lancements (FSR 3.1, camp, échelle 1, Quality contre Native AA, 3 relevés chacun), sauvegardes et réglages du plugin identiques.
Limites : les horodatages sérialisent le travail de la carte et les relevés d'inventaire ralentissent l'image (160 à 300 ms) ; certains segments contiennent des temps d'attente (jusqu'à 280 ms sur la passe vers le back buffer) : exclus (> 8 ms). Les totaux sont environ deux fois ceux d'une image normale, seules les proportions comptent.
Constats (par empreinte de shader, Quality contre Native AA) : rétrécissent bien (rapport 0,35 à 0,65) : calcul `11e63974` (0,85 contre 1,73 ms), `9197666c`, `aa51f803`, `c9f0260b`, `a6a0b6a1`, `e82de664`, `ca178a58`. Ne rétrécissent pas (rapport ~1) : carte d'ombres `22da10b4` (2 ms, 8192x8192, taille fixe), passes de géométrie `5e8c2c1a` / `174bec2e` / `54291010` (sommets), passe plein écran `deef804d`, calculs `b7fe6b3c`, `3d6ebaa8`. Environ 40 à 50 % du temps relevé ne rétrécit pas, comme l'ajustement de FPS le laissait prévoir. `11e63974` rétrécit donc en fait : l'hypothèse précédente était fausse, le gain mesuré en l'ignorant (0,5 ms) relevait du bruit.
Non résolu : les ≈ 1,1 ms de plus que P0 (part fixe 4,0 ms contre 2,9). Ces passes fixes (ombres, géométrie) coûtent pareil à 0,75 et à Quality ; il manque la mesure par passe à `render_scale` 0,75 pour voir laquelle est plus chère en zone réduite. Pas faite.

## P3 : masque réactif, première version (2026-12-06)

Code : `src/fsr/transparents.*` (classement des pipelines : copie de la scène `5dd069a9c80cedd2`, mélange sur R11G11B10F), `control.cpp` (`on_draw` : le premier mélange sur la scène après la copie de la scène = début des transparents), `upscaler.cpp` (`capture_opaque` : copie de la zone de rendu dans une texture du plugin ; `generate_reactive` : `ffxDispatchDescUpscaleGenerateReactiveMask`, scale 1,0, seuil 0,2, valeur binaire 0,9, drapeaux tonemap + seuil + composantes max, d'après l'exemple d'AMD ; le masque R8_UNORM est donné à FSR dans `reactive`). Activation : `nier_fsr_p3.flag` présent au lancement (`trial.ps1 -P3`). Masque T&C : laissé vide (P1 n'a pas trouvé de textures animées ou de réflexions identifiables à y mettre).

Essai en jeu (FSR 3.1.4, Quality, échelle 1, camp, sans puis avec le drapeau) :
- journal : « scène copiée au début des transparents 1500 fois, masque réactif généré 1500 fois » sur 1500 images ; aucun avertissement du moteur ;
- coût : FSR 0,82 ms sans masque, 0,88 ms avec (+0,06 ms, génération incluse) ; 170 contre 169 FPS à l'arrêt ;
- vue de débogage d'AMD : identique à l'œil avec et sans (le camp a peu de transparents ; 2B n'est pas dans la même pose).
Non vérifié : effet sur les traînées (étincelles, fumée, attaques : aucune scène de combat essayée), contenu du masque (non extrait), FSR 4 (peut refuser la génération : le plugin continue alors sans masque), génération d'images, bords de zone.

Export du masque (essai `p3_dump`, FSR 3.1 Quality, camp, 3 relevés de 2 images) : `nier_fsr_dump_*_reactive.raw` et `_opaque.raw` (outil `tools/dump_to_png.py`, format R8 pris en charge). Le masque est nul sur 99,99 % de la zone, maximum 229 (= 0,9 × 255, la valeur binaire demandée) sur environ 0,01 % des pixels (≈ 400) : un petit rectangle à l'emplacement de l'écran bleu animé du mur (aux coordonnées de la scène, ≈ 1570 x 780) et un trait fin près d'une arme ou d'un reflet. Rien pendant la course (0,00 %). Lecture : la détection des transparents et la génération marchent, et marquent bien des éléments mélangés à la scène ; le camp n'a presque rien d'autre. Reste à voir l'effet sur les traînées dans une scène d'effets (combat, étincelles, fumée).

## P3 au parc, emplacement 0 (2026-12-06)

FSR 3.1, Quality, échelle 1, génération coupée, sauvegarde du parc (`p3p_off`, `p3p_on`, `p3p_exp`). Après correction du blocage mutuel du transpop (chien de garde : le crochet des cibles ne prend plus le verrou de l'upscaler hors relevé).

- **Coût** : FSR 0,94 ms sans masque, 1,03 ms avec (+0,09 ms) ; 136,3 contre 134,4 FPS (−1,4 %). Génération du masque : 1500 copies et 1500 masques sur 1500 images, aucun avertissement.
- **Masque exporté** (6 relevés) : 0 pixel marqué dans 2, 19 à 75 pixels dans les 4 autres (zones de 20 à 100 pixels de large, à 229/255), soit moins de 0,003 % de l'image.
- **Scène vue** : à l'arrêt, 2B devant un distributeur et la grille du parc ; en rotation, une place avec arbres et bâtiments. **Aucun feu d'artifice, aucune étincelle ni petit robot dans les captures** : la caméra de chargement ne regarde pas les effets. Les images avec et sans masque ne montrent donc pas de différence exploitable (2B n'est pas dans la même pose d'un lancement à l'autre).
- **Conclusion** : la génération marche, coûte peu, mais l'effet sur les traînées n'est **pas jugé**. Il faut une sauvegarde dont la caméra regarde des effets lumineux ou des particules.

## P3 devant les feux d'artifice (2026-12-06)

Point de vue : sauvegarde rapide de l'utilisateur au parc, puis marche automatique (`tools/trial/goto_spot.py`, option `-Park` de `trial.ps1`) jusqu'à (646,7 ; 14,3 ; 375,6), caméra vers (0,87 ; 0,18 ; -0,46). La sauvegarde n'est pas consommée au chargement (fichiers identiques après). FSR 3.1, Quality, échelle 1, génération d'images coupée, 4 captures espacées de 3 s par lancement. Les trois lancements (`p3f_off`, `p3f_on`, `p3f_exp`) arrivent à environ 2 m de la cible ; l'export arrive un peu plus loin (647,2 ; 15,4 ; 381,7) : la marche n'est pas exactement répétable.

| Lancement | Coût de FSR | FPS |
|---|---|---|
| sans masque | 0,95 ms (FSR 0,84) | 141,1 |
| avec masque | 1,03 ms (FSR 0,92) | 139,6 |

- **Surcoût du masque** : +0,08 ms (+0,06 ms dans le camp). Aucun avertissement.
- **Masque exporté** (3 relevés de 2 images) : au premier relevé 3133 puis 2799 pixels marqués (0,08 %), dans une zone en haut au centre (x 726..1205, y 0..701, valeur max 229), là où sont les feux d'artifice ; aux deux autres relevés 49 à 66 pixels. La lecture du fichier suppose que les octets utiles sont les derniers 2560x1440 du fichier : non vérifié.
- **Effet sur les traînées : non jugé.** Les captures avec et sans masque ne montrent pas les mêmes phases des feux d'artifice (aléatoires), donc une comparaison à l'œil ne prouve rien. Pas de traînée gênante vue dans aucune des deux, mais ce n'est pas une mesure.
- **Pas fait** : FSR 4 avec le masque, génération d'images avec le masque, mesure de traînées sur une séquence (par exemple différence d'images successives), T&C.

## P3, mesure des traînées au parc (2026-12-06)

Outil : `tools/trial/trails.py` (zone haut-centre de l'image : part des pixels de luminance > 200, et gradient horizontal moyen de ces pixels, une étincelle nette a des bords raides). Deux lancements séparés (`p3t_off`, `p3t_on`) ne sont pas comparables : la marche s'est arrêtée à 6 m d'écart, donc cadrage et ciel différents (3,1 % contre 8,7 % de surface), résultat écarté. Le fichier `nier_fsr_p3_pause.flag` (lu en cours de partie, option `-Toggle` de `trial.ps1`) coupe la copie de la scène donc le masque : un seul lancement (`p3k`), caméra immobile (642,0 à 642,2 ; 15,5 ; 384,7 à 385,0), 4 rafales de 30 captures espacées d'environ 0,6 s. Le journal confirme la bascule (0 masque généré dans les fenêtres de pause, 1331 à 1500 sinon).

| Rafale | Surface lumineuse (moyenne, écart-type) | Netteté |
|---|---|---|
| masque coupé 1 | 11,34 % (0,86) | 4,5 |
| masque actif 1 | 10,32 % (1,21) | 5,9 |
| masque coupé 2 | 11,61 % (0,74) | 4,9 |
| masque actif 2 | 10,06 % (1,26) | 6,1 |

- Avec le masque : surface lumineuse environ 12 % plus petite, netteté des pixels lumineux environ 25 % plus haute, dans les deux tours. Cohérent avec des traînées moins étalées.
- **Limites** : un seul lancement et deux tours, feux d'artifice aléatoires, images d'une rafale corrélées. La mesure dit « plus petit et plus net », pas « moins de traînées » : elle ne distingue pas une traînée d'un halo, ni un scintillement d'un détail gagné. Sur la planche de captures (`p3k_feux.png`), je ne vois pas de différence à l'œil. Aucune mesure sur les fumées, ni sur la génération d'images ni avec FSR 4.

## P4, étape 1 : passe de vitesse relevée avec l'option Blur du jeu activée (2026-12-06, essai `p4v`)

L'utilisateur a activé Blur lui-même (SystemData.dat 21:02) ; FSR 3.1, Quality, parc, 3 relevés (arrêt, rotation, course) ; fichiers du jeu identiques avant et après (SystemData, Graphic.ini, SlotData_0, GameData), sauvegardes copiées dans `backup/avant-blur/`.

**Chaîne de passes avec Blur activé** (inventaire 1, numéros de passe) :
- 83 : plein écran, VS `3b0abf28`, PS `4f81d3c6`, lit la profondeur `T151` (R32F, 2560x1440), écrit `T156` (1280x720 RGBA8) : composante caméra.
- 84 : 25 dessins, VS `a4f4147b`, PS `f69e5874`, écrit `T156` : composante objets.
- 87 : plein écran, PS `c86748b9`, lit `T156`, écrit `T155` (640x360 RGBA8) : réduction.
- 88 : plein écran, PS `4b724da8`, lit `T155` et la scène `T157` (R11G11B10F), écrit `T162` (R11G11B10F, taille de la scène) : **application du flou de mouvement**.

**`T156`** : effacée au neutre (127/128), B et A à 0, seuls R et G servent. Format de l'export : 22 octets d'en-tête puis 1280x720x4.

**Ce que le jeu écrit réellement** :
- Passe caméra (`4f81d3c6`) : `0,5 + 2*(déplacement NDC de la caméra) * saturate(z/100)^2 * cb1[0].x` : signée (pas de `saturate` sur le résultat) mais atténuée par `(z/100)^2` : presque nulle pour les points proches. Inutile pour FSR, le plugin calcule déjà la caméra.
- Passe objets (VS `a4f4147b`, ligne 79 du désassemblage) : `add_sat r3.xy, r2.xy, -cb3[0].w` puis `* cb3[0].y`, sortie `0,5 + 2*...` : **les déplacements négatifs et ceux sous le seuil `cb3[0].w` sont écrasés au neutre : le signe est perdu**. Le même VS **déplace les sommets le long du mouvement** (ligne 92, `o0 = r1 + k*(r0-r1)`, facteur 0,3) : la silhouette dessinée est étirée.
- PS objets `f69e5874` : recopie la sortie du VS telle quelle.

**Contenu relevé** (pixels dont R ou G s'écarte du neutre de plus de 3) : arrêt 0 et 325 (deux images), rotation 0 et 0, course 303 et 224. En course : région de 17x37 pixels (x 418 à 434, y 349 à 385 sur 1280x720), R inchangé à 128, G de 131 à 249 : **la vitesse d'objets du jeu ne couvre que quelques centaines de pixels, pas le corps de 2B**, et ne porte que du mouvement vertical positif et fort.

**Conséquence** : la vitesse du jeu n'est pas utilisable telle quelle comme mouvement d'objets. Pour y arriver il faudrait corriger le VS `a4f4147b` (enlever le `saturate` et le seuil, supprimer l'étirement, encoder le signe, par exemple avec une racine pour la précision) avec le réécrivain DXBC du plugin, et neutraliser la passe 88 (sinon le flou revient). Non vérifié : le décalage de précision de RGBA8 en 1280x720 pour des déplacements de l'ordre du demi-pixel par image à 110 FPS, la fonction exacte de `cb3[0].w` et `.y` (valeurs dans `nier_fsr_cb_*.bin`), la possibilité de faire tourner ces passes sans l'option Blur, le coût des passes 83 à 88, les ennemis et les attaques.

### P4, étape 2 : correction du shader de vitesse des objets (hors jeu, pas encore vue en jeu)

`shader_patch::signed_object_velocity` retouche le VS `a4f4147be50789ee` (testé sur le vrai shader, relu au désassemblage) : le `add_sat` du seuil devient `mov r3.xy, r2.xyxx` (suivi de 4 `nop` pour garder la longueur), donc le déplacement garde son signe et n'a plus de seuil ; l'étirement `mul r2.x, r2.x, l(0.3)` devient `l(0.0)`. Variante créée à la création du pipeline et liée à sa place dans tous les cas (`list_state::set_always_variant`), seulement si `nier_fsr_p4.flag` existe au lancement (`trial.ps1 -P4`). Non vérifié : ce que contient la cible de vitesse avec la variante, l'amplitude de `cb3[0].y` (le facteur qui multiplie le déplacement), et rien n'est encore envoyé à FSR.

### P4, étape 2 : résultat en jeu de la variante du shader de vitesse (essai `p4w`, 2026-12-06)

FSR 3.1, Quality, parc, Blur activé, `nier_fsr_p4.flag`. Variante créée (3 pipelines) et liée ; fichiers du jeu et réglages du plugin identiques après. **La vitesse des objets couvre maintenant le personnage et garde son signe** :

| relevé | pixels hors neutre (image 1 / image 2) | zone (x, y sur 1280x720) | R | G |
|---|---|---|---|---|
| arrêt | 1665 / 4126 | 380 à 516, 143 à 472 | 113 à 133 | 121 à 144 |
| rotation | 240 / 1955 | 372 à 461, 208 à 387 | 89 à 142 | 103 à 203 |
| course | 4005 / 5953 | 301 à 451, 172 à 385 | 103 à 156 | 0 à 255 |

(avant : 0 à 325 pixels, tous du même signe.) Constantes `cb3[0]` lues dans l'inventaire : `.x` 0,5 ; `.y` 10 (échelle) ; `.z` 1 ; `.w` 0,005 (seuil). Encodage : `octet/255 = 0,5 + 2 × 10 × (position courante − précédente, en NDC)`. Décodage : déplacement NDC = (octet − 127,5) / 5100 ; en pixels de la scène 2560x1440 : ×1280 en x, ×720 en y (soit 0,25 px par pas d'octet en x), de signe « courante − précédente » : FSR attend l'inverse (précédente − courante) et y vers le bas. Plage : environ ±32 px ; en course certains pixels saturent (G à 0 et 255), donc la vitesse élevée est écrêtée. Non vérifié : l'alignement de cette zone avec le corps de 2B sur une capture, la part de ces pixels qui vient d'autres objets, la résolution (RGBA8) pour les petits mouvements, le cas avec zone réduite (la cible fait toujours 1280x720 mais son viewport est peut-être réduit).

**Ce qu'il reste pour que FSR s'en serve** : (1) lire cette texture dans le calcul de mouvements du plugin (descripteur lisible de `T156`, bon état de ressource au moment du lancement de FSR) et combiner `mouvement = caméra + objet` ; (2) neutraliser la passe 88 (`4b724da8`) qui applique le flou de mouvement visible dans l'image quand Blur est activé ; (3) garder Blur activé dans le jeu, sans quoi la passe de vitesse n'existe pas.

### P4, étape 3 : premier essai de la vitesse des objets envoyée à FSR (essai `p4g`, 2026-12-06) : image cassée, cause probable trouvée

FSR 3.1, Quality (zone réduite 1,5), parc, Blur activé, `nier_fsr_p4.flag`, marche et rotation. Le journal est propre (pas d'erreur FSR, cible de vitesse 1280x720 format 28 lue, vitesse envoyée à FSR sur 985 à 1500 images sur 1500, FSR 1,12 ms). **Mais les captures sont cassées** : seul le coin haut gauche (1707x960, la zone de rendu) montre la scène, le reste est noir ou sombre, avec des images superposées : l'agrandissement n'apparaît pas. FPS 60,0 constant pendant tout l'essai (130 FPS aux essais précédents avec Blur) : non expliqué (je n'ai pas vérifié si c'est un plafond de l'affichage ou du jeu).

**Cause probable** : la passe de flou de mouvement du jeu (`4b724da8`) n'existait pas quand Blur était coupé et n'était pas dans la liste des shaders corrigés pour la zone réduite (P2) ; avec Blur activé elle relit l'écran avec des coordonnées 0..1 sur une scène qui n'occupe que le coin. **C'est un défaut de P2 en soi : Blur activé + mode FSR en zone réduite donnait déjà une image cassée, sans rapport avec P4.** Correction : la passe est ajoutée à la liste de la zone réduite, et sa version « flou coupé » (P4) est aussi corrigée pour la zone réduite. Retouches vérifiées hors jeu sur le vrai shader (18 lectures d'écran remises à l'échelle). Pas encore revu en jeu.

### P4, étape 3 (suite) : essai `p4h` après la correction de la passe de flou (2026-12-06)

Même essai (FSR 3.1, Quality, Blur activé, `nier_fsr_p4.flag`, marche, recul, rotation). Fichiers du jeu et réglages du plugin identiques après. **L'image est entière et nette** sur les deux captures (`p4h/normal_course.png` pendant la marche, `normal_apres.png` après la rotation) : plus de zone noire ni de superposition, pas de flou de mouvement du jeu, 2B sans traînée visible à l'œil. La vitesse des objets arrive à FSR sur 1500 images sur 1500. FSR 0,84 ms (préparation 0,08, recopie 0,04), 134 à 137 FPS : le 60 FPS de l'essai précédent n'est donc pas revenu (je pense qu'il venait de l'image cassée, non vérifié).

Non vérifié : **l'effet de la vitesse des objets sur les traînées** (aucune comparaison avec et sans, à même position ; deux captures seulement, 2B pas en combat) ; la précision du décodage (échelle, sens de l'axe y, saturation en course) ; le cas FSR 4 et la génération d'images (dont la vitesse n'y est pas encore envoyée) ; les ennemis et les attaques ; la vue de débogage d'AMD ; le comportement sans Blur dans le jeu (la vitesse n'existe alors pas, FSR retombe sur la caméra seule).

### P4, étape 4 : mesure de l'effet de la vitesse des objets sur 2B (essai `p4r`, 2026-12-06) : non concluant

Un seul lancement (FSR 3.1, Quality, parc, Blur activé, `nier_fsr_p4.flag`) : marche jusqu'au point de vue, puis 4 rafales de 10 captures pleine résolution pendant que 2B court en tournant (`hold w` et souris), vitesse des objets coupée / active / coupée / active par l'interrupteur `nier_fsr_p4_pause.flag` (même scène, FSR 0,78 à 0,83 ms, vitesse envoyée sur 525 à 885 images sur 1500 selon la part de temps actif). Fichiers du jeu et réglages du plugin identiques après.

Netteté moyenne au centre de l'image (`tools/trial/ghost.py`, gradient de luminance) : coupée 8,35 et 8,76 ; active 5,09 et 10,07 (écarts-types 0,6 à 1,9). **Aucune tendance** : le fond change d'une capture à l'autre, la mesure est dominée par ce bruit. Recadrages côte à côte (captures 3 et 7 de chaque rafale, `p4r_m3.png`, `p4r_m7.png`) : **aucune traînée visible derrière 2B dans les quatre états, aucune différence que je puisse montrer.**

Conclusion honnête : l'essai ne montre ni gain ni dégât de la vitesse des objets ; il ne permet pas de dire que cela améliore l'image. Limites : 2B ne se bat pas, court à une seule vitesse, caméra qui suit (2B reste au même endroit de l'écran, donc son mouvement relatif à l'écran est faible) ; la mesure de netteté ne compare pas la même image. Un meilleur essai demanderait un objet qui se déplace à l'écran (ennemi, machine du parc) et une séquence identique répétée image par image, que le jeu ne permet pas ici.
