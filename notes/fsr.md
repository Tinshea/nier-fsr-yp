# Phase 2 : FSR 3.1 Native AA

## SDK

FidelityFX SDK **1.1.4** (ffx-api, MIT), dépôt officiel `GPUOpen-LibrariesAndSDKs/FidelityFX-SDK`, tag
`v1.1.4`. `python -I tools/fetch_ffx.py` place les fichiers utiles dans `third_party/ffx-1.1.4/` (non
versionné) et vérifie leur empreinte Git.

Signature vérifiée le 2026-12-05 avec `Get-AuthenticodeSignature` sur `amd_fidelityfx_dx12.dll` :
`Valid`, `CN=Advanced Micro Devices`, version 1.0.1.41314.

## Point d'insertion (relevé en jeu du 2026-12-05, grotte)

La scène `R11G11B10F` plein écran passe plusieurs fois de `RENDER_TARGET` à ressource de shader dans une
image. La **dernière** transition précède immédiatement la chaîne de bloom (première cible 1920x1080).
FSR doit s'exécuter là : lire la scène, écrire le résultat dans notre texture, le recopier dans la scène.
Le bloom, la composition, le FXAA et l'interface viennent après.

La scène est aussi copiée au milieu de son dessin (`CopyTextureRegion` vers une seconde texture, états
`0x800`/`0x400`) : ce n'est pas le point d'insertion.

## Contraintes pour la suite

- Tout est enregistré dans la command list du jeu. FSR change les tas de descripteurs, la root
  signature de calcul et le pipeline : il faut suivre ces liaisons (et les tables graphiques, invalidées
  par un changement de tas) et les rétablir après FSR.
- Jitter : décalage sous-pixel du viewport sur les passes de géométrie (pré-passe, scène + `D24S8`). Le
  viewport n'est pas toujours redéfini après un changement de cibles : le réappliquer aussi à ce moment.
- Vecteurs de mouvement : reprojection caméra (vérifiée) + mouvement des objets de la texture `RGBA8`
  1280x720 (flou de mouvement activé ; échelle et signe encore inconnus).
- Désactiver `fxaa` quand FSR est actif.

## Jitter (fait, vérifié en jeu le 2026-12-05)

`src/fsr/jitter` : Halton (2, 3) sur 8 images. Le décalage en pixels, à droite et en bas, est celui à
donner à FSR (`jitterOffset`).

- Décalées : la pré-passe de profondeur et les passes « scène + sa profondeur ».
- Exception : au milieu de la scène, le jeu la copie (`CopyTextureRegion`) puis la relit avec un dessin
  plein écran, profondeur encore branchée. Décalé, ce dessin déplaçait l'image une seconde fois (couleur
  décalée de 2 fois la valeur, profondeur de 1 fois). Le décalage est donc retiré après cette copie,
  jusqu'au prochain changement de cibles.
- Mesure après correction : couleur et profondeur suivent la valeur demandée à une fraction de pixel près.
  Cadence inchangée (environ 170 images/s dans la grotte).
- Vérifié dans la grotte seulement. D'autres effets de ce type peuvent exister ailleurs.

## FSR branché (vérifié en jeu le 2026-12-05, grotte, 2560x1440)

- `src/fsr/control` : lancement quand le jeu quitte la scène pour le bloom (première cible `R11G11B10F`
  plus petite que la scène). Limite : avec une scène en 1920x1080 ou moins, cette règle ne se déclenche pas.
- `src/fsr/upscaler` : copie de la profondeur `D24S8` (typée, non lisible directement), passe de calcul
  (profondeur `R32F` + mouvements caméra `RG16F`), FSR, recopie dans la scène.
- `src/fsr/list_state` : tas de descripteurs, pipeline et paramètres racine du jeu rebranchés ensuite.
- La DLL d'AMD est installée dans `plugins
ier_fsr_ffx\`. Le réglage du menu active jitter et FSR.
- Le pilote AMD remplace FSR 3.1 par **FSR 4** (ressources nommées `FSR4UPSCALER_*` dans le journal).

Résultats :

- Pas de plantage ni d'erreur FSR. Bords nettement lissés à l'arrêt (cheveux, lame), comparé à FSR coupé.
- Coût mesuré : 2,45 ms par image (cible de la spec : moins de 1,5 ms, **non atteinte**).
  Cadence : environ 175 images/s sans, 126 avec.
- En mouvement : pas de traînée vue sur deux captures, mais bords crénelés sur 2B.

Reste à faire : mouvements des objets (texture `RGBA8`), coupure du FXAA, coût, vérification du HUD et
d'autres zones, mouvements de caméra à la souris.


## Choix FSR 4 / FSR 3.1 et coût (2026-12-05)

Version choisie par `ffxQueryDescGetVersions` + `ffxOverrideVersion` ; le contexte est recréé à chaud
(vérifié en jeu depuis le menu pause, sans plantage). Pilote : 4.1.2 et 3.1.4.

Mesures en jeu, grotte, 2560x1440 Native AA, RX 7700 XT :

| version | préparation | FSR | recopie | total | FPS |
|---|---|---|---|---|---|
| 3.1.4 | 0,11 | 1,44 | 0,06 | 1,60 ms | 139 |
| 4.1.2 | 0,11 | 2,25 | 0,06 | 2,41 ms | 125 |

Presque tout le coût est dans la DLL d'AMD. L'objectif < 1,5 ms n'est pas atteint (1,60 avec 3.1).

Le jitter ne s'active que si FSR a tourné à l'image précédente. Une ligne de journal toutes les
1500 images compte pré-passe / bloom / lancements.

**À éclaircir** : dans une partie jouée le 2026-12-05 (à partir de 21:00, ~285 FPS), la caméra n'a
été reconnue sur aucune image pendant 7 minutes : FSR ne tournait pas. Zone inconnue.

## Texture des mouvements du jeu : inutilisable telle quelle

Shaders relevés pendant un déplacement de 2B (`capture/shaders.cpp`).

- Passe caméra (plein écran) : `(ndc - ndc_précédent) * 2 * saturate(z/100)^2 * g_BlurParam.x + 0.5`.
- Passe objets (vertex shader) : `saturate(delta - g_BlurParam.w) * g_BlurParam.y * 2 + 0.5`, avec en
  plus un étirement des sommets le long de la normale (pour le flou).

Le `saturate` coupe les composantes négatives (les anciens relevés le montrent : 128 quand le
déplacement est négatif en y), sauf si `g_BlurParam.w` est négatif, ce que je n'ai pas vérifié.
Piste pour des mouvements d'objets corrects : remplacer ce vertex shader et écrire le delta signé
dans une cible à nous.

## Arrêt de FSR : essais du 2026-12-05 (non reproduit)

Dans la partie de 21:00, le jeu a recréé toutes ses cibles puis le rôle `depth_r32f` n'a plus
jamais été attribué : pas de pré-passe reconnue, donc pas de caméra ni de FSR.

Réduire puis rouvrir la fenêtre produit exactement la même recréation. Huit recréations et un
rechargement de sauvegarde : le rôle est réattribué à chaque fois, FSR continue. Cause inconnue.

Corrigé au passage (défaut réel, mais probablement pas la cause) : les anciens tampons de constantes
recouverts par un nouveau restaient dans la table. Désormais, après 1500 images sans pré-passe, le
journal liste ce que le jeu branche avec une profondeur (lignes « sans pré-passe : »).

## Phase 3 : essai de `lodmod.render_scale = 0.6667` (2026-12-05)

- NAMS réduit toutes les cibles **et le back buffer** (swap chain 1706x960) ; DXGI étire à la
  présentation. Il n'y a pas de passe `UpscaleToBackBuffer` à remplacer, contrairement à SPEC § 5.4.
- Le plugin suit sans changement : pré-passe, caméra et bloom reconnus, FSR sur 1500/1500 images.
- Grotte, FSR 4.1.2 en Native AA à 960p : 1,14 ms, 178 FPS (pleine résolution : 2,41 ms, 125 FPS ;
  sans FSR en pleine résolution : environ 175). L'image est ensuite étirée par DXGI, pas par FSR.

Conception envisagée pour un vrai upscaling : swap chain réelle à la taille de la fenêtre, tampons
intermédiaires à la taille de rendu rendus au jeu par `GetBuffer`, upscaling FSR à `Present`.
Limite : l'interface est alors dans l'image agrandie (à vérifier) ; sinon il faudra trouver où le jeu
la dessine. Cette swap chain servira aussi à la phase 4.

## Phase 3 : agrandissement (essayé en jeu le 2026-12-05)

`src/present/proxy.cpp` : si le jeu demande une image plus petite que l'écran, il reçoit une swap chain
enveloppe ; la vraie suit la taille de la fenêtre (1600x900 à la création, 2560x1440 ensuite). `fsr::prepare`
pendant la scène, `fsr::upscale` juste avant `Present`, étirement sinon.
Un premier essai qui interceptait la vraie swap chain plantait dans `gameoverlayrenderer64.dll`.

Grotte, 960p vers 1440p (`render_scale = 0.6667`), cadrages proches mais pas identiques :

| Réglage | Coût FSR | FPS | Image |
|---|---|---|---|
| FSR 4 | 2,03 ms | ~168 | correcte, fixe et en rotation |
| FSR 3.1 | 0,76 ms | ~177 | **personnage noir, eau aplatie** |
| FSR coupé (étirement) | - | ~184 | correcte |

Défaut FSR 3.1 : non reproduit hors jeu (carré en mouvement sans vecteurs d'objets, drapeaux de contexte
32, 256, 288, 0 et d'envoi 0, 2). Pistes : vecteurs d'objets absents, exposition, profondeur de la vraie scène.

À vérifier : interface en combat, redimensionnement en jeu, changement de `render_scale` en cours de partie
(passer de 1.0 à moins de 1.0 demande un redémarrage pour que FSR agrandisse).

## Clignotement noir (corrigé le 2026-12-05)

Cause : le jeu lie la cible de pré-passe de profondeur plusieurs fois par image (59 puis 356 dessins, dans deux
command lists) et le jitter avançait à chaque fois. Profondeur et couleurs décalées différemment : objets noirs,
dès l'image du jeu, avant FSR. Correction : un décalage par image (`jitter::next_frame` à la présentation).
Cela explique aussi le « personnage noir » attribué à FSR 3.1 ; le même code servait en Native AA.

Vérifié dans la grotte : 12 images consécutives sans noir (FSR 4, 960p vers 1440p), FSR 3.1 normal.
Agrandi FSR 4 ~161 FPS, agrandi FSR 3.1 ~179 FPS, natif FSR 4 ~127 FPS.
Reste : textures un peu moins nettes qu'en natif (biais de mip, netteté), vecteurs d'objets, combat non testé.
Outils de diagnostic : `nier_fsr_dump.flag`, `nier_fsr_nojitter.flag` à côté du plugin.
FXAA coupé dans `lodmod.toml` à la demande de l'utilisateur.

## Netteté (2026-12-05, pas encore vue en jeu)

`src/fsr/mip_bias` : en agrandissement, samplers de textures répétées décalés de log2(rendu/affichage) - 1.
Renforcement FSR à 0,5 par défaut (Native AA compris), réglable en cours de partie : `nier_fsr_nettete.txt`.
À vérifier : nombre de samplers touchés (journal), scintillement des textures, intérêt à l'oeil.

Vérifié en jeu (grotte, 0,75x, FSR 4) : 10 samplers décalés ; netteté 0 % : 156 FPS, 2,22 ms ; 50 % : ~141 FPS,
2,50 ms, détails visiblement plus nets (images fixes) ; 12 images sans noir ni scintillement. Combat et
mouvement non testés. Changer `render_scale` en jeu masque la fenêtre, même sans le plugin (NAMS) : le plugin la
réaffiche. L'agrandissement et le décalage de textures demandent un redémarrage après un changement depuis 1x.

## Phase 4 : génération d'images (2026-12-05)

`src/fsr/framegen` : swap chain FidelityFX créée à la place de l'ordinaire (réglage « Frame Generation » lu au
démarrage, Off par défaut), toujours derrière l'enveloppe ; préparation avec la profondeur et les mouvements de
caméra ; coupée sur les images sans scène. Pas d'image sans interface (HUD) : l'interface est interpolée aussi.
Les mouvements d'objets ne sont pas fournis (seul le flux optique de FidelityFX les suit).

Vérifié en jeu (grotte, images fixes et une rotation de caméra) : 2K natif ~95 images calculées, ~190 affichées
(123 sans) ; 0,75x ~120 calculées, 240 affichées (limite du jeu) ; aucun plantage, fermeture propre.
Non testé : combat, HUD, cinématiques, piratage, Alt+Tab, latence ressentie, changement d'échelle en jeu avec
la génération active.

Piège : la swap chain FidelityFX ne crée ses tampons qu'à GetBuffer ; présenter sans l'avoir appelé fait
perdre le device.

## Retour de jeu et diagnostic (2026-12-06)

Utilisateur : flou « à mort » en bougeant, saccades (0,75x + génération).

- **Génération d'images = blocage à la réduction de la fenêtre** (reproduit 3 fois sur 3, dès le premier cycle ;
  sans génération : 6 cycles sur 6). Piles : le thread d'affichage FidelityFX est dans `dxgi` Present ->
  `SetWindowLong` (attend le thread de la fenêtre), qui lui attend l'affichage dans FidelityFX.
  `MakeWindowAssociation(NO_WINDOW_CHANGES)` sans effet (retiré). À résoudre avant de la proposer.
- Caméra en rotation, sans génération : sortie FSR nette, léger lissage des traits fins.
- En course : épée et cheveux sont **déjà flous dans l'image du jeu avant FSR**. Options du jeu relevées :
  `Blur On`, `Anti-Aliasing SMAA`, `FidelityFX CAS On` (en plus de la netteté FSR). Effet de `Blur Off` non vérifié.
- Saccades (camp, immobile et course) : 0 à-coup hors chargements ; combat non mesuré. Le journal note
  désormais les à-coups toutes les 10 s (intervalle entre présentations du jeu, pas les images affichées).

## Génération d'images : mise en conformité avec la documentation AMD (SDK 1.1.4)

Sources : `docs/techniques/` du dépôt GPUOpen (swap chain, frame interpolation, upscaler, guide combiné).

Corrigé :
- `PrepareCameraInfo` (position et axes de la caméra) n'était pas fourni ; obligatoire depuis 3.1.4.
- Ordre : réglage de l'image puis préparation (même numéro) ; le numéro avance de 1 par présentation.
- Verrou gardé pendant la présentation (contextes FidelityFX non réentrants entre threads).
- `MakeWindowAssociation(DXGI_MWA_NO_WINDOW_CHANGES)` sur la fabrique de la swap chain, comme l'exemple.
- Fonction d'attente (`WAITCALLBACK`) : traite les messages envoyés à la fenêtre.
- **Blocage à la réduction** : le jeu demande le plein écran exclusif ; `Present` y attend sans la fonction
  d'attente (`compositionFenceCPU`) pendant que DXGI modifie la fenêtre depuis le thread d'AMD. Avec la
  génération, l'enveloppe remplace l'exclusif par un plein écran sans bordure. Essais : 2 x 6 réductions
  sans blocage, génération active (1492 à 1500 images intercalées sur 1500), fermeture propre.

Vérificateur d'AMD : fichier `plugins
ier_fsr_debugcheck.flag` (génération et FSR 3.1 ; avec FSR 4 le
drapeau fait refuser l'agrandissement). Aucune alerte sur le test hors jeu ni en jeu avec FSR 3.1.
`nier_fsr_fgonly.flag` n'affiche que les images générées.

Écarts restants avec la documentation :
- vecteurs de mouvement de la caméra seule (AMD : tous les objets) ;
- pas de masque réactif ni de masque transparence/composition ;
- interface du jeu interpolée avec l'image (AMD : la traiter à part) ;
- en agrandissement, FSR passe sur l'image finale, après les effets et avec l'interface (AMD : avant).

Non essayé : combat, cinématiques, changement de mode d'écran dans les options avec génération.
