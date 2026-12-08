# Bilan de P4 (2026-12-06)

P4 de `SPEC_AMD.md` : mouvements des objets. Détails et mesures : `passes.md` (sections P4), formule de décodage : `rendu.md`.

## Ce qui est fait

- **Passe de vitesse relevée avec Blur activé** (essai `p4v`) : caméra (PS `4f81d3c6`, passe 83) puis objets (VS `a4f4147b` + PS `f69e5874`, 25 dessins, passe 84) dans `T156` (RGBA8 1280x720), réduction (PS `c86748b9`, `T155` 640x360), puis application du flou (PS `4b724da8`, passe 88). Tout cela **avant** le bloom, donc avant FSR.
- **Défaut de la vitesse du jeu** : le VS des objets ramène à zéro les déplacements négatifs et ceux sous un seuil (`add_sat`, `cb3[0].w` = 0,005) et étire les sommets (facteur 0,3). Résultat : 0 à 325 pixels hors neutre, tous du même signe.
- **Retouches DXBC** (`shader_patch.cpp`, testées sur les vrais shaders, relues au désassemblage, 17 tests) : VS objets avec signe, sans seuil ni étirement ; PS caméra qui écrit le neutre (la cible ne contient alors que les objets) ; PS de flou dont le décalage devient nul (la scène ressort telle quelle).
- **FSR lit la vitesse** (`upscaler.cpp`) : descripteur de la cible, transition d'état autour du calcul, échantillonnage au plus proche (pas bilinéaire) dans la zone de rendu réduite, `mouvement = objet` pour un pixel hors neutre (±1 octet) et caméra ailleurs. Envoyée à FSR sur 1500 images sur 1500 (essai `p4h`).
- **Défaut de P2 trouvé et corrigé** : avec Blur activé, la passe de flou lisait l'écran sans tenir compte de la zone réduite, et l'image était cassée avec le mode FSR (coin haut gauche seul, reste noir). La passe est dans la liste de la zone réduite, aussi sans le drapeau P4.
- **Activation** : `nier_fsr_p4.flag` présent au lancement (variantes de shaders créées à la création des pipelines) ; `nier_fsr_p4_pause.flag` (lu en cours de partie) n'envoie plus la vitesse à FSR sans rien retirer du reste, pour comparer dans un même lancement.
- **Outils** : `trial.ps1 -P4`, `-Run`, `tools/trial/ghost.py` (netteté et recadrages).

## Critères (SPEC) : état

| Point / critère | État |
|---|---|
| 1. `Blur` ne commande que le flou de mouvement ; passe de vitesse sans l'option | **Non vérifié** : je n'ai pas cherché si l'option commande aussi la profondeur de champ, ni essayé de faire tourner la passe sans l'option. Constaté seulement : sans Blur il n'y a pas de passe de vitesse, avec Blur il y en a une. L'option est donc **requise**. L'aide du menu ne le dit pas encore. |
| 2. Neutraliser le flou de mouvement, aucun flou visible | **Oui** : captures `p4h` et `p4r` sans flou de mouvement visible. |
| 3. Décoder échelle et signe par calibration | **Partiel, non concluant** : calibration hors jeu sur le relevé en course (`tools/calibrate_velocity.py`, détail dans `rendu.md`). Signe de y confirmé ; signe de x non tranché ; **l'échelle mesurée est de 0,25 à 0,5 fois le décodage**, avec un minimum peu marqué. Hypothèse non vérifiée : vitesse calculée par pas de 60 Hz alors que le jeu rend à environ 150 images par seconde. |
| 4. `mouvement = caméra + objet`, bilinéaire, zone réduite | **Partiel** : remplacement, pas addition (la cible ne contient plus la caméra) ; échantillonnage au plus proche ; zone réduite gérée, mais seul le cas Quality (1,5) est vu. Vitesse en demi-résolution : donnée du jeu, limite connue (bords d'objets à 0,5 pixel de la vitesse près). Saturation vers ±32 pixels en course. |
| 5. Génération d'images reçoit les mêmes mouvements | **Par construction, non essayé** : le rappel de préparation reçoit la même texture de mouvements. Aucun lancement avec génération d'images. |
| Moins de traînées sur 2B et les ennemis | **Non démontré** : mesure `p4r` non concluante (aucune tendance, aucune traînée visible dans les quatre états), pas de combat ni d'ennemi. |
| Vue de débogage d'AMD cohérente | **Non fait.** |
| Pas de flou de mouvement visible | **Oui.** |

## Ouvert

1. **Aucun gain montré.** Un essai valable demande un objet qui se déplace à l'écran (ennemi, machine du parc) et une séquence répétée à l'identique.
2. **Blur requis dans le jeu** alors que l'utilisateur l'avait coupé à cause du flou. Pas de moyen trouvé de s'en passer.
3. **FSR 4, génération d'images, combat, vue de débogage d'AMD** : non essayés avec la vitesse des objets.
4. **Calibration** : faite hors jeu, non concluante (voir ci-dessus). Pour trancher, il faut le même relevé avec le jeu limité à 60 images par seconde, ce que le plugin ne sait pas faire (limiteur de diagnostic à écrire) ; sinon, accepter que l'échelle soit inconnue.
5. **Aide du menu** : dire que Blur doit rester activé ; **réglage dans le menu** pour la vitesse des objets (aujourd'hui un fichier drapeau, lu au lancement).
6. **Cause du 60 FPS** vu sur l'essai à l'image cassée : non établie (attribuée à l'image cassée, sans preuve).
7. **Par défaut** : la vitesse des objets est un réglage du menu « FSR Object Velocity », coupé par défaut (redémarrage nécessaire) ; `nier_fsr_p4.flag` force toujours l'activation. Je ne recommande pas de l'activer : gain non montré, et elle oblige à activer Blur.

## Essai du 2026-12-07 : 2B qui court de côté (`p6s`)

FSR 4, Quality, échelle 1, génération d'images, image sans interface, Blur activé, vitesse ramenée à la durée de l'image ; `trial.ps1 -Strafe` (course D puis A, rafales de 10 captures, vitesse coupée / active / coupée / active).

- **La vitesse arrive à FSR** : 1076 à 1113 fois sur 1500, soit chaque image où FSR a tourné. Aucune erreur ni avertissement.
- **Première moitié faussée** : jusqu'à 00:44:39 le jeu était bridé à exactement 60 images par seconde (sans doute le plafond « événement » de NAMS juste après le chargement), puis la génération s'est coupée 6,8 s. Les rafales 1 tombent dedans ; seules les rafales 2 sont comparables (94 images rendues par seconde).
- **Netteté au centre** : coupée 10,53, active 9,77 (écarts-types 3,6 et 3,0) : aucune différence mesurable. La caméra ne reste pas fixe pendant la course de côté (décor différent d'une capture à l'autre) : mesure grossière.
- **Captures** (`p6s_m2_*.png`, recadrages côte à côte) : 2B elle-même est nette dans les deux états ; l'arme portée dans le dos laisse une traînée dans les deux (coupée : capture 6, image dédoublée ; active : capture 5, traînée étirée). **Aucun gain montré, aucune aggravation démontrée.**
- **Coût** : FSR 4 en Quality vers 2560x1440 coûte 3,3 à 3,6 ms sur la RX 7700 XT (contre environ 1 à 1,5 ms pour FSR 3.1 dans les essais P5 au même endroit).

## Constat de l'utilisateur en jeu (2026-12-07)

Réglages : `render_scale = 1.0` dans `lodmod.toml`, mode Quality, FSR 4, génération d'images, Blur activé dans le jeu, « FSR Object Velocity » activé. L'utilisateur rapporte qu'en courant et en attaquant, **2B n'a plus de flou**. C'est le premier constat favorable à la vitesse des objets ; mes captures (`p6s`) n'avaient montré ni gain ni aggravation. Les deux changements ayant été faits ensemble (échelle de rendu et vitesse des objets), la part de chacun n'est pas séparée.

## Option Blur forcée en mémoire (2026-12-07)

`src/fsr/blur_force.cpp` : quand la vitesse des objets est demandée, le plugin lit `SystemData.dat` (Blur = entier à l'octet 40), cherche le même bloc de réglages en mémoire et y met Blur à 1, sans rien écrire sur le disque. La copie qui décide est dans `game.bin+0x14222a0` ; elle doit être forcée dès le lancement (surveillée toutes les 20 ms pendant 3 minutes), avant que le jeu fasse ses choix de rendu.

- Essai `p6c` (forçage 30 s après le chargement) : vitesse des objets envoyée 0 fois, le jeu avait déjà décidé.
- Essai `p6d` (Blur coupé dans le fichier, forçage 0,7 s après la swap chain) : vitesse des objets envoyée à FSR à chaque image (1500 sur 1500 à l'arrêt), image correcte. Le fichier de l'utilisateur est resté intact.
- Pas encore vérifié : ce qu'affiche le menu Options du jeu (Blur peut y apparaître activé), et une version du jeu différente (l'adresse dans game.bin changerait ; il reste alors la recherche générale, trop tardive).

## Clôture (P6, 2026-12-08)

- Points 2, 5 et 7 : Blur forcé en mémoire, réglage du menu actif par défaut, aide à jour ; `nier_fsr_p4.flag` retiré.
- Point 3 : FSR 4 et génération d'images avec la vitesse des objets mesurés (série P6) ; vue de débogage d'AMD cohérente avec le vérificateur sans avertissement (`p6v_fsr31_check`). Combat non essayé.
- Point 1 : gain confirmé par l'utilisateur en jeu (2B ne laisse plus de traînée), pas de mesure chiffrée.
- Point 4 (calibration) et 6 (60 FPS de l'essai cassé) : laissés au futur projet de benchmark.
