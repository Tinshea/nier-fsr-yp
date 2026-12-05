# Déroulé d'une image (relevés du 2026-12-05, D3D12, 2560x1440, YP 4.0.1)

Relevés faits avec la touche Fin (`src/capture/frame_graph.cpp`). Les numéros de textures changent
d'un lancement à l'autre : le plugin les reconnaît à leur usage.

## Ordre des passes

1. Pré-passe : `R32F` plein écran + profondeur `D24S8` (effacées à 1.0), ~400 dessins.
2. Ombres : atlas `R32F` 8192x8192.
3. Masque d'ombres `RGBA8`, puis passes `R11G11B10F`.
4. Scène : `R11G11B10F` plein écran (effacée à 0 0 0 1) + `D24S8`.
5. **Avec flou de mouvement seulement** : `RGBA8` 1280x720 (effacée à 0.5 0.5 0 0), 1 + ~21 dessins,
   puis `RGBA8` 640x360.
6. Transparents, bloom (1920x1080 et moins), profondeur de champ.
7. `RGBA8` x2 (anti-aliasing / tone map ?), `R11G11B10F`, back buffer.

## Constats

- La profondeur `D24S8` n'a aucune transition d'état sur une image : elle reste en `DEPTH_WRITE`.
- Sans flou de mouvement, la passe `RGBA8` 1280x720 n'existe pas du tout.
- Aucun marqueur PIX ni nom de ressource.

## À vérifier

- Contenu et encodage des textures (copies `nier_fsr_dump_*.raw`, `tools/dump_to_png.py`).
- Profondeur : inversée ? (effacement à 1.0 : à priori non). Le `R32F` est-il linéaire ?
- Vitesse en demi-résolution 8 bits : suffisante pour FSR, ou reconstruire les vecteurs caméra
  depuis la profondeur ?
- Où l'interface (HUD) est dessinée (point d'insertion de FSR).

## Contenu vérifié (copies du 2026-12-05, flou de mouvement activé)

- Scène `R11G11B10F` : image complète avant post-traitement, sans interface HUD.
- `D24S8` : profondeur matérielle **non inversée** (proche = petit, loin -> 1.0). Silhouettes correctes.
- `R32F` plein écran : profondeur linéaire normalisée (médiane ~0.0017).
- Passe `RGBA8` 1280x720 : 1 dessin puis ~67 dessins par image, effacée à environ (0.5, 0.5, 0, 0).

## Vecteurs de mouvement (tests pilotés, grotte des ruines, 2026-12-05)

| Situation | Contenu de la texture `RGBA8` 1280x720 |
|---|---|
| Caméra qui tourne (2 essais, dont une rotation de 4 s), 2B immobile | neutre partout (127/128) |
| Tout immobile | neutre partout |
| 2B qui court | valeurs non neutres seulement sur les parties animées (R 127..149, G 127..158) |

- La texture ne contient que le mouvement **des objets**. Le mouvement de la caméra n'y est pas :
  il faudra le reconstruire depuis la profondeur et les matrices caméra (à trouver, comme pour le jitter).
- Neutre = 127 ou 128 (effacement observé à 0.498 et 0.502). `B` et `A` toujours nuls.
- Échelle et signe de l'encodage objet : inconnus.

## Outils de test

- `tools/gamectl.py` : clavier, souris et capture de la fenêtre du jeu (seulement au premier plan).
- `nier_fsr_capture.flag` dans `bins\plugins\` déclenche un relevé sans la touche Fin.
- Clavier AZERTY : les codes envoyés sont des positions (`w` = touche Z, `a` = touche Q).
