# Bilan de P5 (2026-12-06)

P5 de `SPEC_AMD.md` : image sans interface (« HUDLess ») pour la génération d'images. Relevé des passes : `passes.md` (essai `p5m`).

## Ce qui est fait

- **Où le jeu dessine son interface** (relevé avec et sans menu pause) : dans `T169` (R11G11B10F, taille d'affichage), après le calcul `d61ae07f` ; passe 133 en jeu, passes 47 et suivantes avec le menu. La copie finale `006932cb` écrit ensuite `T169` dans l'image de la swap chain (R8G8B8A8) sans la modifier.
- **Détection** (`control.cpp`) : le premier dessin avec mélange sur une cible R11G11B10F à la taille d'affichage, sans profondeur, jamais branchée avant dans l'image et branchée après le lancement de FSR. Les cibles sont suivies avec leur ressource (`on_targets`).
- **Copie et conversion** (`fsr/hudless.cpp`) : FidelityFX refuse tout format autre que R8G8B8A8 (essais : R11G11B10F et R16G16B16A16F refusés à la création du contexte, erreur 3 ; R8G8B8A8 accepté). La cible est donc copiée telle quelle sur la command list du jeu, puis convertie en R8G8B8A8 par notre propre command list soumise juste avant la présentation (`fsr_control::on_present`), sans toucher à l'état du jeu.
- **Transmission** (`framegen.cpp`) : `HUDLessColor` dans le réglage de chaque image (un seul réglage par image, jamais en double). Destruction : le contexte est détruit avec la texture, après l'attente des présentations.
- **Activation** : `nier_fsr_p5.flag` présent au lancement ; `trial.ps1 -P5`.

## Mesures (FSR 3.1, Quality, échelle 1, génération d'images, vérificateur d'AMD actif, parc)

- **Copie** : 1500 images sur 1500 (essai `p5b`) ; 1490 à 1492 sur 1500 pendant l'essai Alt+Tab (`p5d_alt`). Transmise à FidelityFX à chaque image (1500 sur 1500). Aucune copie par le chemin « au branchement de la swap chain » : il ne sert pas dans cette scène.
- **Génération** : 1500 images intercalées sur 1500 dans `p5b` ; 1490 à 1492 dans `p5d_alt`.
- **Coût de FSR** : 1,41 à 1,51 ms avec l'image sans interface (`p5b`, vérificateur actif) contre 1,04 à 1,07 ms sans (`p5c_ref`, vérificateur actif aussi) : environ 0,4 ms de plus (copie, conversion).
- **Vérificateur d'AMD** : aucun avertissement ni erreur. **Alt+Tab ×6** : 6 sur 6, fenêtre jamais bloquée.
- **Sauvegardes, SystemData.dat, Graphic.ini, réglages du plugin** identiques après chaque lancement.

## Travail asynchrone (point 3)

Option `nier_fsr_p5_async.flag` (`trial.ps1 -P5Async`) : contexte créé avec `FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT`, `allowAsyncWorkloads = true`, et l'image sans interface en double tampon (la texture donnée à FidelityFX alterne d'une image à l'autre, comme le demande AMD).

Mesure (essais `p5t_sync` et `p5t_async`, mêmes réglages : FSR 3.1, Quality, échelle 1, génération d'images, image sans interface, vérificateur actif, point d'accès, caméra immobile, trois fenêtres de 1500 images chacun) :

| | Synchrone | Asynchrone |
|---|---|---|
| Intervalle moyen des images rendues | 9,17 à 9,18 ms | 9,34 à 9,38 ms |
| 99e centile | 10,07 à 10,23 ms | 10,64 à 10,87 ms |
| Pire intervalle | 10,77 à 11,37 ms | 11,26 à 11,89 ms |
| Images à plus de 1,5 fois la moyenne | 0 | 0 |
| Images intercalées | 1500 sur 1500, 0 attente | 1500 sur 1500, 0 attente |
| Coût de FSR | 1,06 ms | 1,12 à 1,13 ms |

**Décision : synchrone.** L'asynchrone est environ 2 % plus lent ici et un peu moins régulier ; aucun avertissement des deux côtés. Il reste disponible derrière le drapeau. Limite : une seule scène, un seul GPU (RX 7700 XT) ; AMD note que le gain dépend du matériel.

## Cadence (point 4)

- Écran principal : 2560x1440 à 240 Hz. Avec la génération d'images, le jeu rend ici environ 109 images par seconde (9,17 ms) et en affiche donc environ 218, sous les 240 Hz.
- AMD demande un rendu légèrement sous la moitié de la fréquence d'affichage, soit un peu moins de 120 images par seconde rendues pour 240 Hz. Sur cette machine on n'y arrive pas (109), donc **aucune limite d'images n'est à imposer**. Si le jeu dépasse 118 images rendues avec la génération (carte plus rapide, scène plus légère), choisir une limite de 118 dans NAMS ; pour un écran de 144 Hz, 70.
- Les 60 images par seconde vues pendant les chargements ou les menus sont la cadence du jeu sans scène préparée, pas un réglage.
- Le plugin n'impose rien : le journal contient « P5 : régularité sur 1500 images rendues » (moyenne, 99e centile, pire, images lentes) pour juger sur n'importe quelle machine.

## Changement fenêtré / plein écran (point 5)

Essai `p5w` (FSR 3.1, Quality, échelle 1, génération d'images, image sans interface, vérificateur actif) : après le chargement, Alt+Entrée deux fois (fenêtre, puis retour), envoyés par le script, à 12 secondes d'écart.

- **Journal** : à chaque changement le jeu redemande son mode (« plein écran demandé par le jeu : non » puis « oui »), la swap chain est recréée (textures de 2560x1440, sortie de l'interpolation de FidelityFX recréée), la génération se coupe puis se rétablit **deux images plus tard** (images 19884 puis 19886 ; 21138 puis 21140).
- **Effet** : un à-coup d'environ 0,2 s à chaque changement (images les plus longues : 222,8 ms, 180,1 ms), puis retour à 9,2–9,4 ms par image rendue, 1498 à 1500 images intercalées sur 1500 (7 à 8 attentes sur la fenêtre du changement, 0 ensuite).
- **Aucun avertissement ni erreur** du vérificateur d'AMD dans tout le journal. Le jeu ne se bloque pas. L'image sans interface continue d'être copiée et transmise à chaque image (1498 à 1500 sur 1500).
- **Captures** (`p5w_a1.png` fenêtré, `p5w_a2.png` retour) : l'image est correcte dans les deux modes. En mode fenêtré une bande noire d'environ 60 pixels apparaît en bas de la capture : c'est la zone cliente de la fenêtre, pas cherchée plus loin (le remplacement par « sans bordure » du proxy existait avant P5).
- Sauvegardes, `SystemData.dat`, `Graphic.ini` et réglages du plugin identiques après l'essai.
- **Limites** : Alt+Entrée seulement (pas le menu d'options du jeu), un seul écran de 240 Hz, pas d'essai de redimensionnement de la résolution.

## Ce qui n'est pas montré

- **Gain visible** : sur ta sauvegarde le HUD est caché ; seul le réticule est dessiné. Sur les images générées seules il est net avec et sans l'image sans interface (`p5_reticule.png`) : un réticule fixe n'est pas abîmé par l'interpolation. Pour voir un écart, il faut une scène avec jauges et textes visibles qui bougent.
- **Menu pause** : aucune image n'est intercalée dans les menus (pas de scène préparée), donc rien à comparer là.
- **Images sans interface dans le jeu** : si une image n'a pas de dessin d'interface, la texture garde le contenu de l'image précédente (le chemin « image finale » ne s'est jamais déclenché ici). Compteur dans le journal : `P5 : ... au branchement de la swap chain`.

## Suite possible

1. Une scène avec le HUD visible (tu l'actives) pour mesurer la netteté des textes et jauges avec et sans l'image sans interface.
2. Un changement de résolution depuis le menu du jeu avec la génération.
3. P6, seulement sur ton accord.
