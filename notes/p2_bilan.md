# Bilan de P2 (2026-12-06)

P2 de `SPEC_AMD.md` : le jeu dessine la scène dans le coin haut-gauche de ses cibles pleine taille, FSR agrandit cette zone. Détails et mesures : `passes.md` (étapes 1 à 5 et recherches), `reference.md` (P0), `benchmark.md`.

## Ce qui est fait

- **Zone réduite** (`src/fsr/region.*`, `frame_graph.cpp`) : viewports et scissors réduits pour les cibles de la taille de l'écran (et ses divisions), FSR lit cette zone.
- **Passes qui lisent l'écran, corrigées** : 11 passes simples (UV × échelle), 2 flous de peau, masque d'ombres (vertex shader DXIL précompilé, `shadow_mask_vs.inc`), occlusion ambiante `a6a0b6a1` et brouillard volumétrique `e82de664` (reconstruction de la position, `fit_screen`). Outils : `shader_patch.*`, `tools/dxbc/`.
- **Modes FSR** : Native AA 1,0, Quality 1,5, Balanced 1,7, Performance 2,0, Ultra Performance 3,0 (ratios lus auprès de FidelityFX), décalage de mipmap `-log2(ratio) - 1` même en Native AA, phases de jitter selon le ratio. Réglage « FSR Mode » dans le menu de NAMS, `nier_fsr.json`, YP devkit.
- **Ancien chemin retiré** : `fsr::prepare/upscale`, agrandissement et `frame_dump` dans `proxy` (qui reste une enveloppe de copie pour la génération d'images). Avec `render_scale` ≠ 1, un mode FSR est ignoré et journalisé.
- **Outils d'essai** : `trial.ps1` (`-Mode`, `-Skip`, `-Check`, `-Passtime`, `-Views` avec marche et rotation), `p2_compare.ps1`, mesure du temps GPU par passe (`passtime.*`).

## Critères de réussite (SPEC) : état

| Critère | État |
|---|---|
| Image ni décalée, ni étirée, ni coupée | Vu sur les captures regardées (camp, 5 modes, FSR 4 et 3.1, rotation Quality) ; bords droit et bas non contrôlés à part |
| Vérificateur d'AMD (FSR 3.1) sans avertissement | Oui, 4 lancements (Quality, Performance, Quality + génération), activation confirmée par le journal |
| Vue de débogage d'AMD cohérente | Qualitativement oui (mouvements = contours et 2B en marche, quasi nul à l'arrêt) ; panneaux non légendés d'après la doc d'AMD |
| Netteté comparée à P0 | **Partiel** : finesse 9 à 11 % plus basse à Quality qu'à `render_scale` 0,75 (ratio plus grand, 1,5 contre 1,33) ; aucun mode à ratio égal ; mouvement non évalué |
| FPS et coût par mode comparés à P0, perte > 10 % signalée | Oui, aucune perte > 10 % ; Native AA égal, Quality +9 % en FSR 4, 0 % en FSR 3.1 (voir ci-dessous) |
| 6 Alt+Tab sans blocage | Oui, 2 × 6 (FSR 3.1 Quality ; FSR 4 Performance + génération d'images) ; image après rétablissement non vérifiée |

Chiffres clés (camp, 2560x1440, à l'arrêt, FPS calculées) : FSR 4 : 113 / 136 / 141 / 146 / 154 (Native AA à Ultra) ; FSR 3.1 : 126 / 171 / 180 / 190 / 204. P0 : 0,75 = 125 (FSR 4) et 171 (FSR 3.1). Génération d'images, Quality : 111 (FSR 4) et 132 (FSR 3.1) calculées, comme P0.

## Ouvert

1. **Gain à Quality** : FSR 3.1 ne fait pas mieux que P0 à 0,75 malgré 21 % de pixels en moins. L'ajustement du temps de scène (≈ 4,0 ms fixes contre ≈ 2,9 ms pour P0) laisse ≈ 1,1 ms inexpliquées. Les ombres et la géométrie ne rétrécissent pas (comme en P0) ; `11e63974` rétrécit bien ; `3d6ebaa8` sans effet mesurable. Le relevé par passe à `render_scale` 0,75 n'a pas pu être fait (voir 2).
2. **`render_scale` 0,75 depuis le retrait de l'ancien chemin** : le jeu demande alors une image 1920x1080 ; deux lancements d'essai ont montré la fenêtre sur le second écran (1920x1080) et se sont arrêtés au menu de chargement, sans mesure. Cause non confirmée. Pour quelqu'un qui jouait avec 0,75 : utiliser un mode FSR avec `render_scale` 1. À vérifier par l'utilisateur.
3. **Passes pas corrigées** : calcul `3d6ebaa8` (aucun effet visible ni mesuré dans le camp) ; passes après le bloom (profondeur de champ, flou de mouvement, anticrénelage du jeu) jamais observées ; `a6a0b6a1` / `e82de664` corrigés mais seulement vus dans le camp.
4. **Non vérifié** : netteté en mouvement continu, autres lieux, bords de la zone (lectures au-delà), interface à la résolution de l'écran (non isolée), changement de mode sans redémarrage, ligne du menu vue dans le vrai launcher (le test du menu passe sur le vrai `NAMS.exe`), profondeur agrandie pour les passes « A » (non étudiée, non nécessaire jusqu'ici), FSR 4 avec le vérificateur (il refuse de tourner).
5. **Défaut connu hors P2** : `menu_test` plante environ 1 fois sur 40 (avant P1 déjà), cause inconnue.

## Incident d'outillage

Entre la recherche par élimination et la correction du script (commit « Essais : -Skip n'écrase plus… »), `trial.ps1 -Skip` ne restaurait pas `nier_fsr.json`. Réglage rétabli depuis la sauvegarde `{"frame_generation": true}` ; l'état de test est dans `backup/settings-etat-apres-essais-skip.json`. Les lancements sans `-Skip` n'étaient pas concernés.

## Clôture (P6, 2026-12-08)

- Point 2 : `render_scale` 0,75 avec mode coupé charge normalement (130 FPS, `p6v_scale075`) ; le blocage venait de l'outillage (fenêtre sur le second écran).
- Point 4 : changement de version de FSR en cours de partie vérifié ; changement de mode : au lancement suivant (écart justifié, voir `conformite_amd.md`). FSR 4 refuse toujours le vérificateur.
- Point 5 : `menu_test` 60 fois de suite sans échec.
- Point 1 (écart de 1,1 ms) et passes après le bloom : laissés au futur projet de benchmark.

## Suite

P3 (masque réactif) ne commence qu'avec l'accord de l'utilisateur. P6 reprendra le point 1.
