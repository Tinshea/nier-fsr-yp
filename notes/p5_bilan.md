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

## Ce qui n'est pas montré

- **Gain visible** : sur ta sauvegarde le HUD est caché ; seul le réticule est dessiné. Sur les images générées seules il est net avec et sans l'image sans interface (`p5_reticule.png`) : un réticule fixe n'est pas abîmé par l'interpolation. Pour voir un écart, il faut une scène avec jauges et textes visibles qui bougent.
- **Menu pause** : aucune image n'est intercalée dans les menus (pas de scène préparée), donc rien à comparer là.
- **Images sans interface dans le jeu** : si une image n'a pas de dessin d'interface, la texture garde le contenu de l'image précédente (le chemin « image finale » ne s'est jamais déclenché ici). Compteur dans le journal : `P5 : ... au branchement de la swap chain`.
- **Points 3 à 5 de la spécification** : le travail asynchrone n'est pas mesuré (`allowAsyncWorkloads` reste faux) ; le conseil de cadence n'est pas écrit ; le changement fenêtré / plein écran avec génération n'est pas essayé.

## Suite possible

1. Une scène avec le HUD visible (tu l'actives) pour mesurer la netteté des textes et jauges avec et sans l'image sans interface.
2. Écrire les conseils de cadence et essayer le changement fenêtré / plein écran.
3. P6, seulement sur ton accord.
