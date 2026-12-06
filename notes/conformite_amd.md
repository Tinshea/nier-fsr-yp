# P6 : conformité avec les consignes d'AMD

Audit de la « Quick start checklist » (`amd/combined.md`) et des tableaux d'entrées de `amd/super-resolution-upscaler.md`.
Chaque ligne : **conforme**, **écart justifié**, ou **non vérifié** (dit tel quel). Rien n'est marqué conforme sans une
vérification en jeu, un test hors jeu, ou la lecture du code citée en face.

## 1. Checklist de démarrage

| Consigne d'AMD | État | Preuve ou raison |
|---|---|---|
| API FidelityFX unique, DLL signée par AMD | conforme | DLL téléchargée par `tools/fetch_ffx.py` avec l'empreinte Git de chaque fichier ; la signature se vérifie avec `Get-AuthenticodeSignature` (`notes/fsr.md`). Non revérifiée dans cette séance. |
| Upscaling d'abord, génération ensuite | conforme | Ordre des phases P0 à P5. |
| Jitter correct | conforme | Test `jitter_ffx` (nouveau) : pour les cinq modes à 2560x1440, le nombre de phases (8, 18, 23, 32, 72) et chaque décalage du plugin sont identiques à ceux que renvoie la vraie DLL (écart maximal 0,000000 px). La mise à jour des phases au changement de mode est dans `control.cpp`. Le jitter est appliqué dans les passes de géométrie seulement (`notes/passes.md`). |
| Bonne place des post-traitements | conforme, avec points ouverts | FSR est lancé au début du bloom, sur la scène HDR ; ombres, occlusion ambiante, brouillard, reflets sont avant et travaillent sur la zone réduite (`notes/passes.md`, `notes/p2_bilan.md`). Points ouverts : l'écart de 1,1 ms de coût à Quality reste expliqué en partie seulement (`notes/p2_bilan.md`). |
| Bon usage du masque réactif | conforme, effet petit | P3 : masque généré par `ffxQueryDescUpscaleGenerateReactiveMask` avec la scène sans transparents ; coût mesuré 0,08 ms, vérificateur d'AMD sans avertissement, effet visible petit sur les feux d'artifice (`notes/p3_bilan.md`). Réglage « Reactive mask » dans le menu. FSR 4 : aucun effet montré. |
| Bon usage du masque de transparence et de composition | écart justifié | Non fournie. Le masque réactif fait le travail pour ce que le jeu dessine ; la scène sans transparents ne donne pas de séparation fiable pour cette seconde masque. Non essayée. |
| Bon biais de mip | conforme | `mip_bias.cpp` : `log2(rendu / affichage) - 1`, aussi en Native AA (test `mip`). Suit le mode lu au démarrage ; un changement de mode en jeu agit au lancement suivant (écrit dans l'aide du menu). |
| Contexts de génération et de swap chain | conforme | `framegen.cpp` : contexte de génération et swap chain FidelityFX. |
| Prepare dispatch et configure | conforme | Une fois par image, avec un `frameID` unique (un doublon déclencherait un reset). Vérificateur d'AMD actif : aucun avertissement. |
| Double tampon quand nécessaire | conforme | L'image sans interface est en double tampon en mode asynchrone (`frame & 1`) ; le mode synchrone, gardé par défaut, n'en a pas besoin. |
| Interface : texture sans interface (option 3 d'AMD) | conforme, gain non montré | P5 : copie au premier dessin de l'interface, conversion en R8G8B8A8 (le seul format accepté par FidelityFX ici), transmise à chaque image (1500 sur 1500). Critère « textes et jauges nets sur les images générées seules » **non démontré** : le HUD est caché dans la sauvegarde de test. |
| Génération synchrone ou asynchrone | conforme | Les deux sont implémentées ; mesurées : l'asynchrone est environ 2 % plus lent ici, le synchrone est gardé (`notes/p5_bilan.md`). |
| Arrêt : désactiver la génération, retirer rappel de présentation, texture sans interface et texture d'interface, puis détruire | **écart** | `destroy_context()` coupe la génération (`configure(false)`), attend les présentations, puis détruit le contexte. Mais `configure(false)` retransmet encore la texture sans interface (`g_hudless_ready` est vrai à ce moment) et ne retire pas le rappel de présentation. AMD demande de les retirer avant de détruire. Aucun incident observé à la fermeture, mais **non corrigé et non testé** : à faire (une ligne : couper `g_hudless_ready` avant `configure(false)`), avec un essai de fermeture. |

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
| `viewSpaceToMetersFactor` | écart justifié | 1 : l'échelle du jeu en mètres n'est pas connue. |
| Mémoire de travail | non vérifié | Les tableaux d'AMD (par exemple 106 Mo à 2560x1440 en Quality) n'ont pas été comparés à la mémoire vidéo réellement prise. |

## 3. Ce qui reste à faire pour clore P6

- **Mesures finales par mode** (FPS calculées et affichées, coût de FSR, latence ressentie demandée à toi) : non faites dans cette séance, elles demandent des lancements du jeu et ton ressenti.
- **Drapeaux et diagnostics** : 19 drapeaux de diagnostic existent (liste ci-dessous). Aucun n'a encore été retiré. Garder pour le débogage AMD : `nier_fsr_debugcheck.flag`, `nier_fsr_upscale_debug.flag`, `nier_fsr_fg_debug.flag`, `nier_fsr_fg_tearlines.flag`, `nier_fsr_fg_resets.flag`, `nier_fsr_fgonly.flag`. Pour les autres, le choix est ouvert (voir ci-dessous).
- **Arrêt de la génération** : l'écart du tableau 1.

Drapeaux présents dans le code : `debugcheck`, `passtime`, `p4`, `p2`, `nojitter`, `upscale_debug`, `p5_async`, `p5`, `p4_pause`, `p3_pause`, `p3`, `p2skip.txt`, `inventory`, `fgonly`, `fg_tearlines`, `fg_resets`, `fg_debug`, `capture`, `bench` (tous `nier_fsr_*.flag` sauf indication).
