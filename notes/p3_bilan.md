# Bilan de P3 (2026-12-06)

P3 de `SPEC_AMD.md` : masque réactif pour les effets transparents. Détails et mesures : `passes.md` (sections P3), `benchmark.md`.

## Ce qui est fait

- **Début des transparents repéré** (`src/fsr/transparents.*`, `control.cpp`) : copie de la scène `5dd069a9c80cedd2`, puis premier dessin avec mélange sur la scène R11G11B10F. Confirmé dans `passes.md` ; 1500 copies sur 1500 images, au camp comme au parc.
- **Copie de la scène** dans une texture du plugin (zone de rendu), puis **génération du masque** par FidelityFX (`ffxDispatchDescUpscaleGenerateReactiveMask`, valeurs de l'exemple d'AMD : échelle 1,0, seuil 0,2, valeur 0,9, `APPLY_TONEMAP | APPLY_THRESHOLD | USE_COMPONENTS_MAX`), `R8_UNORM`, passé dans `reactive` de FSR.
- **Masque T&C laissé vide** : P1 n'a trouvé ni texture animée ni réflexion à y mettre.
- **Activation** par `nier_fsr_p3.flag` présent au lancement ; `nier_fsr_p3_pause.flag` (lu en cours de partie) coupe la copie donc le masque, pour comparer dans un même lancement.
- **Blocage mutuel corrigé** : le crochet des cibles de rendu prenait le verrou de l'upscaler, ce qui bloquait le jeu à la coupure de la génération d'images (transpop). Corrigé et confirmé par l'utilisateur ; chien de garde (piles exactes des threads) conservé.
- **Outils** : export du masque (`dump_to_png.py`), marche automatique `-Park` jusqu'au point de vue des feux d'artifice, `-Toggle`, `trails.py`, trajet de la caméra dans le journal.

## Critères de réussite (SPEC) : état

| Critère | État |
|---|---|
| Traînées réduites sur étincelles, fumée, effets d'attaque | **Partiel** : étincelles de feux d'artifice seulement. Masque coupé puis actif dans un même lancement : surface lumineuse environ 12 % plus petite, pixels lumineux environ 25 % plus nets, sur 2 tours. Pas de différence nette à l'œil ; la mesure ne distingue pas une traînée d'un halo. Fumée et attaques : non essayées |
| Coût ajouté mesuré | Oui : +0,06 ms (camp), +0,08 ms (parc), FSR 3.1 Quality. FSR 4 non mesuré |
| Vérificateur d'AMD sans avertissement | **Non vérifié avec le masque** : aucun lancement P3 n'a eu `nier_fsr_debugcheck.flag` (0 activation dans les journaux). Aucun avertissement du moteur de journal, mais ce n'est pas le vérificateur |

## Ouvert

1. **Vérificateur d'AMD avec le masque** : un lancement `-Check -P3` à faire avant de passer le masque par défaut.
2. **Fumée et effets d'attaque** : demande une sauvegarde sur de la fumée ou un combat.
3. **FSR 4 avec le masque** : peut refuser la génération ; le plugin continue alors sans masque, non vu en jeu.
4. **Génération d'images avec le masque** : non essayée.
5. **Contenu du masque** : marque environ 3000 pixels autour des feux d'artifice et 50 à 70 hors effets ; l'hypothèse que les octets utiles de l'export sont les derniers 2560x1440 n'est pas vérifiée.
6. **Marche automatique** : arrivée à ±6 m d'un lancement à l'autre ; deux lancements séparés ne sont donc pas comparables, seule la bascule dans un lancement l'est.
7. **Par défaut** : le masque reste derrière le drapeau tant que 1 à 4 ne sont pas faits.
8. Hérité de P2 : écart de 1,1 ms à Quality (P6), `render_scale` 0,75 depuis le retrait de l'ancien chemin, passes après le bloom, netteté en mouvement.

## Incidents d'outillage

Rafales de captures vides (accolades dans un `-f` PowerShell) et chemin cassé (`\n` lu comme un retour à la ligne) : deux lancements vides, corrigés, sans effet sur le jeu ni sur les sauvegardes.

## Suite

P4 (mouvements des objets) ne commence qu'avec l'accord de l'utilisateur.
