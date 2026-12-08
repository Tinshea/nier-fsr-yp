# P6 : conformité avec les consignes d'AMD

Audit de la « Quick start checklist » (`amd/combined.md`) et des tableaux d'entrées de `amd/super-resolution-upscaler.md`.
Chaque ligne : **conforme**, **écart justifié**, ou **non vérifié** (dit tel quel). Rien n'est marqué conforme sans une
vérification en jeu, un test hors jeu, ou la lecture du code citée en face.

## 1. Checklist de démarrage

| Consigne d'AMD | État | Preuve ou raison |
|---|---|---|
| API FidelityFX unique, DLL signée par AMD | conforme | Signature revérifiée le 2026-12-08 : `amd_fidelityfx_dx12.dll` « Valid », Advanced Micro Devices. DLL téléchargée par `tools/fetch_ffx.py` avec l'empreinte Git de chaque fichier ; la signature se vérifie avec `Get-AuthenticodeSignature` (`notes/fsr.md`). Non revérifiée dans cette séance. |
| Upscaling d'abord, génération ensuite | conforme | Ordre des phases P0 à P5. |
| Jitter correct | conforme | Test `jitter_ffx` (nouveau) : pour les cinq modes à 2560x1440, le nombre de phases (8, 18, 23, 32, 72) et chaque décalage du plugin sont identiques à ceux que renvoie la vraie DLL (écart maximal 0,000000 px). La mise à jour des phases au changement de mode est dans `control.cpp`. Le jitter est appliqué dans les passes de géométrie seulement (`notes/passes.md`). |
| Bonne place des post-traitements | conforme, avec points ouverts | FSR est lancé au début du bloom, sur la scène HDR ; ombres, occlusion ambiante, brouillard, reflets sont avant et travaillent sur la zone réduite (`notes/passes.md`, `notes/p2_bilan.md`). Points ouverts : l'écart de 1,1 ms de coût à Quality reste expliqué en partie seulement (`notes/p2_bilan.md`). |
| Bon usage du masque réactif | conforme, effet petit | P3 : masque généré par `ffxQueryDescUpscaleGenerateReactiveMask` avec la scène sans transparents ; coût mesuré 0,08 ms, vérificateur d'AMD sans avertissement, effet visible petit sur les feux d'artifice (`notes/p3_bilan.md`). Réglage « Reactive mask » dans le menu. FSR 4 : aucun effet montré. |
| Bon usage du masque de transparence et de composition | écart justifié | Non fournie et non essayée : le plugin ne produit que le masque réactif. Aucune raison technique n'a été établie ; c'est une piste ouverte. |
| Bon biais de mip | conforme | `mip_bias.cpp` : `log2(rendu / affichage) - 1`, aussi en Native AA (test `mip`). Suit le mode lu au démarrage ; un changement de mode en jeu agit au lancement suivant (écrit dans l'aide du menu). |
| Contexts de génération et de swap chain | conforme | `framegen.cpp` : contexte de génération et swap chain FidelityFX. |
| Prepare dispatch et configure | conforme | Une fois par image, avec un `frameID` unique (un doublon déclencherait un reset). Vérificateur d'AMD actif : aucun avertissement. |
| Double tampon quand nécessaire | conforme | L'image sans interface est en double tampon en mode asynchrone (`frame & 1`) ; le mode synchrone, gardé par défaut, n'en a pas besoin. |
| Interface : texture sans interface (option 3 d'AMD) | conforme, gain non montré | Active par défaut depuis le 2026-12-07 (`nier_fsr_p5_off.flag` la coupe). P5 : copie au premier dessin de l'interface, conversion en R8G8B8A8 (le seul format accepté par FidelityFX ici), transmise à chaque image (1500 sur 1500). Critère « textes et jauges nets sur les images générées seules » **non démontré** : le HUD est caché dans la sauvegarde de test. |
| Génération synchrone ou asynchrone | conforme | Les deux sont implémentées ; mesurées : l'asynchrone est environ 2 % plus lent ici, le synchrone est gardé (`notes/p5_bilan.md`). |
| Arrêt : désactiver la génération, retirer rappel de présentation, texture sans interface et texture d'interface, puis détruire | conforme dans le code, non déclenché en jeu | Corrigé le 2026-12-07 : `destroy_context()` retire l'image sans interface (`g_hudless_ready = false`) avant `configure(false)`, attend les présentations, puis détruit. Le plugin ne pose ni rappel de présentation ni texture d'interface. Fermeture non réessayée en jeu depuis. |

## 2. Tableaux d'entrées de l'upscaler

| Entrée / option | État | Valeur dans le plugin |
|---|---|---|
| Couleur, HDR | conforme | Scène HDR (R11G11B10F) ; drapeaux `HIGH_DYNAMIC_RANGE` et `AUTO_EXPOSURE` à la création (`upscaler.cpp`). |
| Profondeur | conforme, non inversée | Profondeur matérielle D24 non inversée (`notes/rendu.md`) ; aucun drapeau `DEPTH_INVERTED` ni `DEPTH_INFINITE` ; `cameraNear`, `cameraFar`, `cameraFovAngleVertical` lus de la caméra (`camera.cpp`). Copie en R32F pour FSR. |
| Vecteurs de mouvement | conforme pour la caméra, partiel pour les objets | Résolution de rendu, en pixels, `motionVectorScale = {1, 1}`. Caméra : reconstruits depuis les matrices, vérifiés (`notes/rendu.md`). Objets : vitesse du jeu corrigée, mais calibration non concluante (`notes/p4_bilan.md`). |
| Masque de transparence et de composition | écart justifié | Voir ci-dessus. |
| Masque réactif | conforme | Voir ci-dessus. |
| Exposition | conforme | Automatique (`AUTO_EXPOSURE`), `preExposure = 1`. |
| Taille de rendu | conforme | Taille donnée par `ffxQueryDescUpscaleGetRenderResolutionFromQualityMode` ; ratios Native AA 1,0, Quality 1,5, Balanced 1,7, Performance 2,0, Ultra Performance 3,0 (relevés ci-dessus à 2560x1440 : 2560x1440, 1706x960, 1505x847, 1280x720, 853x480). |
| `reset` | conforme | Vrai au changement de mode, de version, ou après une caméra discontinue. |
| Netteté (`sharpness`, `enableSharpening`) | conforme | Réglage « FSR sharpness » (0 à 100 par 25). |
| `frameTimeDelta` | conforme | Durée de l'image en ms. |
| `viewSpaceToMetersFactor` | écart justifié | 1 : valeur neutre, l'échelle du jeu en mètres n'a pas été recherchée. |
| Mémoire de travail | conforme, mesurée | Relevée au journal à la création (requêtes `GPU_MEMORY_USAGE` de FidelityFX), 2560x1440 : FSR 3.1.4 218 Mo (34 Mo partageables), FSR 4.1.2 196 Mo, génération d'images 214 Mo ; 92 Mo pour FSR 4 à 1920x1080. La requête de la swap chain de génération ne répond pas (« ? » au journal). |

## 3. Clôture de P6 (2026-12-08)

- **Mesures finales par mode** : faites, `notes/p6_mesures.md`. Latence ressentie : à juger par l'utilisateur en jeu.
- **Drapeaux retirés** : `nier_fsr_p2.flag` (zone forcée, remplacée par le mode du menu), `nier_fsr_p3.flag` et `nier_fsr_p4.flag` (remplacés par les réglages « FSR Reactive Mask » et « FSR Object Velocity »), `nier_fsr_nojitter.flag`.
- **Gardés pour le débogage d'AMD** : `debugcheck`, `upscale_debug`, `fg_debug`, `fg_tearlines`, `fg_resets`, `fgonly`.
- **Gardés comme outils d'essai** (utilisés par `tools/trial/trial.ps1`, utiles au futur projet de benchmark) : `bench`, `capture`, `inventory`, `passtime`, `p2skip.txt`, `p3_pause`, `p4_pause` (comparaison dans un même lancement), `p5_off` (coupe l'image sans interface), `p5_async` (travail asynchrone, mesuré plus lent).
- **Arrêt** : corrigé, l'enveloppe de la swap chain coupe la génération et détruit le contexte avant de libérer la swap chain, puis détruit le contexte de la swap chain. En jeu, NieR quitte sans libérer sa swap chain (aucune ligne « arrêt : » au journal après fermeture normale, 3 essais) : Windows libère tout à la fin du processus. Le chemin n'est donc pas exercé.
- **Vérifié en jeu le 2026-12-08** (`p6v_*`) : FSR 3.1 + génération d'images + vitesse des objets avec le vérificateur d'AMD, aucun avertissement ; vue de débogage d'AMD cohérente (2B a ses propres vecteurs, presque aucune zone découverte à l'arrêt) ; passage de FSR 4 à FSR 3.1 en cours de partie : nouveau contexte 3.1.4, coût 2,57 → 1,07 ms, image intacte ; `render_scale` 0,75 avec mode coupé : chargement normal, 130 FPS (le blocage de P2 venait de l'outillage).
- **Écarts justifiés restants** : masque de transparence et de composition non fourni ; `viewSpaceToMetersFactor` = 1 ; changement de mode FSR (zone de rendu) au lancement suivant seulement, parce que le ratio est inscrit dans les shaders retouchés à la création des pipelines (la version de FSR, elle, change immédiatement).

Drapeaux présents dans le code : `debugcheck`, `passtime`, `p4`, `p2`, `nojitter`, `upscale_debug`, `p5_async`, `p5`, `p4_pause`, `p3_pause`, `p3`, `p2skip.txt`, `inventory`, `fgonly`, `fg_tearlines`, `fg_resets`, `fg_debug`, `capture`, `bench` (tous `nier_fsr_*.flag` sauf indication).
