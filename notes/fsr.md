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

