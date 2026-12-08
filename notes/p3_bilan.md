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
| Vérificateur d'AMD sans avertissement | Oui pour FSR 3.1 Quality au parc, sans génération d'images (voir le complément en bas) ; avant ce lancement, aucun essai P3 n'avait activé le vérificateur |

## Ouvert

1. **Vérificateur d'AMD avec le masque** : fait pour FSR 3.1 Quality au parc ; reste avec la génération d'images et en combat.
2. **Fumée et effets d'attaque** : demande une sauvegarde sur de la fumée ou un combat.
3. **FSR 4 avec le masque** : peut refuser la génération ; le plugin continue alors sans masque, non vu en jeu.
4. **Génération d'images avec le masque** : non essayée.
5. **Contenu du masque** : marque environ 3000 pixels autour des feux d'artifice et 50 à 70 hors effets ; l'hypothèse que les octets utiles de l'export sont les derniers 2560x1440 n'est pas vérifiée.
6. **Marche automatique** : arrivée à ±6 m d'un lancement à l'autre ; deux lancements séparés ne sont donc pas comparables, seule la bascule dans un lancement l'est.
7. **Par défaut** : le masque est un réglage du menu « FSR Reactive Mask » (Auto : actif avec FSR 3.1, coupé avec FSR 4, décidé le 2026-12-06 malgré les points 1 à 4 encore ouverts). Le fichier `nier_fsr_p3.flag` force toujours l'activation.
8. Hérité de P2 : écart de 1,1 ms à Quality (P6), `render_scale` 0,75 depuis le retrait de l'ancien chemin, passes après le bloom, netteté en mouvement.

## Clôture (P6, 2026-12-08)

- Points 1, 3 et 4 : vérificateur d'AMD avec le masque et la génération d'images fait (aucun avertissement) ; FSR 4 accepte le masque. Restent combat et fumée (points 1 et 2) : il faut une sauvegarde en combat.
- Point 7 : `nier_fsr_p3.flag` retiré, le masque ne dépend plus que du réglage du menu.

## Incidents d'outillage

Rafales de captures vides (accolades dans un `-f` PowerShell) et chemin cassé (`\n` lu comme un retour à la ligne) : deux lancements vides, corrigés, sans effet sur le jeu ni sur les sauvegardes.

## Suite

P4 (mouvements des objets) ne commence qu'avec l'accord de l'utilisateur.

## Complément : vérificateur d'AMD avec le masque (2026-12-06, essai `p3v`)

FSR 3.1.4, Quality, échelle 1, parc, `-Check -P3`. Le journal contient « FSR : vérificateur AMD activé », puis le masque généré sur 433 à 1500 images par tranche de 1500 (844 à 1500 ensuite), et **aucun** message « FSR avertissement » ni « FSR erreur » (le rappel du vérificateur écrit sous ce libellé, `upscaler.cpp`). Critère « vérificateur sans avertissement » : rempli pour FSR 3.1, Quality, parc, sans génération d'images. Coût de FSR 1,02 ms à l'arrêt devant les feux, 1,33 ms au début du lancement (même valeur dans les autres essais, non expliquée : scène différente ?). Non vérifié : génération d'images avec le masque et le vérificateur, autres modes, combat. Le journal disait « contexte créé ... (Native AA) » alors que le mode était 2 (Quality, ratio 1,5) : c'était un libellé hérité de l'ancien chemin. Dans le code, `native` veut dire « FSR est enregistré dans la liste du jeu, sortie dans une texture du plugin » (par opposition à l'agrandissement de l'image finale, retiré en P2) ; la taille de rendu max du contexte est celle des cibles du jeu et la zone réellement rendue vient du mode. Le libellé devient « contexte créé dans la liste du jeu, rendu max 2560x1440 » (non revu en jeu : prochain lancement).

## Complément : FSR 4 avec le masque (2026-12-06, essais `p3f4` avec, `p3f4off` sans)

FSR 4.1.2, Quality, échelle 1, parc, vérificateur coupé (FSR 4 refuse de tourner avec lui). Avec le masque : contexte créé sans erreur, masque généré sur 884 à 1500 images par tranche de 1500, aucune ligne d'erreur, d'avertissement ou de refus dans le journal (les lignes « contenu refusé 0 » sont des compteurs de la caméra), image entière (`p3f4_c.png`).

**Coût de FSR** : dans les deux lancements, 3,70 ms pendant les 3 à 4 premiers relevés après la création du contexte (environ 1 à 2 minutes, pendant la marche), puis 2,43 à 2,44 ms (FSR seul 2,31 à 2,33) tant que la caméra est immobile devant les feux d'artifice. Sans masque : 2,43 à 2,44 ms, FPS 112 à 116 ; avec masque : 2,43 à 2,45 ms, 116 FPS. **Le masque n'ajoute pas de coût mesurable avec FSR 4** (le temps de FSR inclut la génération du masque, voir `upscaler.cpp`), alors qu'il ajoute 0,08 ms avec FSR 3.1 : non expliqué. La phase à 3,70 ms existe aussi sans masque : ce n'est pas le masque (cause inconnue : démarrage de FSR 4, marche ?). Le « 2,3 ms » de P2 au camp est donc retrouvé.

Non vérifié : que FSR 4 se serve du masque (aucune comparaison de traînées avec et sans), génération d'images, fumée et attaques.

## Complément : traînées avec FSR 4, masque coupé puis actif (2026-12-06, essai `p3k4`)

FSR 4.1.2, Quality, échelle 1, parc, même méthode que `p3k` (un lancement, caméra immobile, 4 rafales de 30 captures, `trails.py`). Bascule confirmée par le journal (1500 masques par tranche hors pause, 302 à 487 aux transitions). Caméra différente de l'essai FSR 3.1 (position 637,1 à 637,5 ; 14,1 ; regard plus haut, pente 0,22) : les chiffres ne se comparent pas à ceux de FSR 3.1, seulement entre eux.

| Rafale | Surface lumineuse (moyenne, écart-type) | Netteté |
|---|---|---|
| masque coupé 1 | 0,68 % (0,63) | 23,8 |
| masque actif 1 | 0,65 % (0,73) | 27,4 |
| masque coupé 2 | 0,78 % (0,78) | 25,2 |
| masque actif 2 | 0,80 % (0,79) | 25,7 |

**Pas d'effet net avec FSR 4** : la surface ne bouge pas (écart plus petit que l'écart-type) et la netteté monte de 15 % au premier tour mais de 2 % au second, alors qu'avec FSR 3.1 les deux tours allaient dans le même sens (surface -12 %, netteté +25 %). Les feux d'artifice sont en partie hors de la zone mesurée (surface lumineuse moyenne 0,7 % au lieu de 11 %), donc peu d'étincelles comptées. Résultat : on ne montre ni un effet ni son absence ; la mesure est trop faible. Ce qui est établi : FSR 4 accepte le masque, sans coût mesurable. Pas établi : qu'il s'en serve.

## Complément : génération d'images avec le masque et le vérificateur (2026-12-06, essai `p3fg`)

FSR 3.1.4, Quality, échelle 1, parc, génération d'images activée, `-Check -P3`. Journal : « FSR : vérificateur AMD activé » et « génération d'images : vérificateur AMD activé » ; contexte de génération 2560x1440 (scène 1707x960) ; masque généré sur 1500 images par tranche de 1500 ; 1500 images intercalées sur 1500 (0 attente) ; **aucune ligne d'avertissement ni d'erreur** (FSR ou génération d'images) ; 106 à 112 FPS affichées. Coût de FSR 1,14 ms (préparation 0,13, FSR 0,96), contre 1,02 ms sans génération d'images : la préparation passe de 0,07 à 0,13 ms. Critère « vérificateur sans avertissement » : rempli aussi avec la génération d'images, FSR 3.1 Quality, au parc. Non vérifié : image générée jugée à l'œil (captures `p3fg_*.png` non regardées), traînées avec la génération d'images, FSR 4 avec génération (vérificateur impossible), fumée, attaques, combat.
