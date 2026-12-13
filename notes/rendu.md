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

## Caméra (relevés des constantes, 2026-12-05)

Méthode : `nier_fsr_cb_N.bin` (constantes liées pendant un relevé), puis `tools/find_camera.py`.

- Projection de la scène 3D : `m00 = 1.20630`, `m11 = 2.14453` (champ vertical 50°), `m10 = -1.000010`,
  terme de translation en profondeur `-0.1`, soit plan proche 0,1 et lointain environ 10000.
  Profondeur non inversée.
- Vue x projection : rangée par lignes, vecteur colonne (`clip = M * monde`). Elle change quand la
  caméra tourne, et légèrement d'une image à l'autre même sans action.
- Aucun jitter : les lignes 0 et 1 sont orthogonales à la direction de visée.
- Les autres matrices (champ `1.24870 / 2.21992`, identiques quand la caméra tourne) ne sont pas la
  caméra de la scène.

Reste à faire : vérifier la matrice par reprojection avec la profondeur ; savoir quel emplacement fait
foi (les blocs de 4 Kio relevés débordent sur des constantes voisines) ; trouver comment injecter le
jitter dans toutes les passes de la scène.

## Piège : NAMS et les violations d'accès

NAMS intercepte toute violation d'accès avant les `__try/__except` du plugin, écrit un crashdump puis
fige le jeu ("Heartbeat Flatline"). Sur un fil à nous, le jeu continue derrière une fenêtre « NieR:Automata has
crashed », et meurt quand elle se ferme (b4_s78). Lire la mémoire du jeu avec `ReadProcessMemory`, jamais en direct
sous `__try`. Couvert par `tests/constants_test.cpp`.

## Vérification de la caméra par reprojection (2026-12-05)

Outil : `tools/check_reprojection.py`, sur deux images successives (`nier_fsr_dump_N_f1_*` et `f2_*`).
`transform = VP(image 1) * inverse(VP(image 2))`, appliquée à `(2u-1, 1-2v, profondeur D24, 1)`.

| Relevé (grotte, 55000 points) | Écart médian sans correction | Écart médian avec la caméra |
|---|---|---|
| Caméra en rotation (39 px de déplacement) | 3,51 | 0,21 |
| Caméra immobile (0,2 px) | 0,30 | 0,21 |

Écarts sur le canal vert, échelle 0..255. Décaler la prédiction de 0,5 px dans n'importe quelle
direction fait passer la médiane de 0,21 à environ 0,55 : le minimum est net et centré.

Conclusion : les mouvements de caméra se reconstruisent depuis la profondeur D24S8 et la matrice
vue x projection. Profondeur utilisable telle quelle comme `z` normalisé.

À résoudre pour l'usage en direct : plusieurs matrices candidates coexistent dans les blocs relevés
(les autres prédisent 46 à 51 px, probablement des images plus anciennes). L'outil retient la bonne en
comparant les images ; le plugin devra identifier l'emplacement exact sans cette comparaison.

## Caméra en direct et vue de contrôle

- Bloc caméra : constantes liées au paramètre racine 0 du calcul pendant la pré-passe de profondeur ;
  vue (octet 0), projection (64), produit (128). Un seul par image sur les relevés. `src/camera/`.
- Vue de contrôle, touche Origine : rien, profondeur, mouvements reconstruits depuis la caméra
  (gris = immobile). Dessinée dans notre command list avant `Present`. `src/view/`.
- Vérifiée en jeu le 2026-12-05 (grotte) : profondeur correcte ; mouvements gris uniforme à l'arrêt et
  colorés quand la caméra tourne ; caméra connue sur 1500 images sur 1500 en jeu ; environ 160 FPS avec
  ou sans vue ; aucun plantage. Les objets animés n'ont que le mouvement dû à la caméra.

## Vitesse des objets du jeu (P4, 2026-12-06)

Cible `T156`, RGBA8 1280x720 (demi-résolution de la scène 2560x1440), seuls R et G servent ; effacée au neutre (octet 128). Écrite avec l'option `Blur` du jeu seulement, avant le bloom. Lue par la passe de flou (PS `4b724da8`) et, avec le drapeau P4, par le calcul de mouvements du plugin.

- **Écriture (VS `a4f4147b`, constantes `cb3[0]` = 0,5 ; 10 ; 1 ; 0,005)** : `octet / 255 = 0,5 + 2 x 10 x d`, où `d` est la différence, en NDC, entre la position courante et la précédente du sommet (matrices courantes `cb0` et précédentes `cb3[1..4]`, monde précédent `cb9`), de signe « courante moins précédente », y vers le haut. Origine du jeu : seuil `0,005` et `saturate` (déplacements négatifs ramenés à zéro), étirement des sommets par 0,3 : supprimés par la variante du plugin.
- **Décodage** : `d = (octet - 128) / 255 / 20`. Déplacement attendu par FSR (précédente moins courante), en pixels de la zone de rendu `W x H` : `(-d.x x W / 2, +d.y x H / 2)`. Un pas d'octet vaut environ 0,25 pixel en x sur 2560 ; plage environ ±32 pixels ; au-delà, le pixel est écrêté.
- **Zone réduite (P2)** : la cible est dessinée dans la même fraction de son coin que la scène ; texel lu = `uv x taille de la cible / ratio`.
- **Caméra** : le PS `4f81d3c6` (atténué par `(z/100)^2`) est neutralisé par le plugin, la cible ne contient alors que les objets ; un pixel est « objet » s'il porte la marque du plugin dans le bleu (`fsr/motion_shader.h`, distance comparée à celle de la scène), ou, sans marque, s'il s'écarte du neutre de plus d'un octet. La vitesse de l'objet contient la caméra.
- **Non vérifié** : la précision aux bords d'objets en demi-résolution, les valeurs au-delà de ±32 pixels.

### Calibration hors jeu (2026-12-06), `tools/calibrate_velocity.py`, relevé `p4w` n° 3 (2B qui court)

Méthode : pour les texels de vitesse hors neutre dont le mouvement décodé fait au moins 3 px (1358 échantillonnés), écart moyen de couleur entre un bloc de 13x13 pixels de l'image 2 et le bloc de l'image 1 décalé de `k x mouvement décodé`.

| k | -2 | -1,5 | -1 | -0,5 | 0 | 0,5 | 1 | 1,5 | 2 |
|---|---|---|---|---|---|---|---|---|---|
| écart moyen | 10,74 | 9,79 | 8,80 | 7,72 | 6,90 | **6,46** | 7,78 | 8,95 | 9,88 |

- **Signe** : les facteurs positifs font mieux que les négatifs (k = +1 : 7,78 ; k = -1 : 8,80). Inverser y seul à k = 1 empire (8,76 contre 7,78) : **le sens de y décodé est le bon**. Inverser x seul ne change presque rien (7,82) : **le sens de x n'est pas tranché**.
- **Échelle** : le minimum est vers **k = 0,25 à 0,5, pas 1**. Il est peu marqué (6,46 contre 6,90 à k = 0). Avec les texels de 8 px et plus : 0 → 6,45 ; 0,5 → 6,33 ; 1 → 9,17. **Le déplacement décodé est donc plus grand que le déplacement mesuré entre les deux images.**
- **Hypothèse non vérifiée** : le jeu calcule la vitesse sur un pas de simulation (environ 60 Hz) alors que les images sont rendues plus vite (environ 150 par seconde) ; le rapport 6,7 ms sur 16,7 ms vaut 0,4, ce qui colle avec le minimum. Autre indice : au repos (relevé 1) les deux images de la scène sont strictement identiques (écart 0,00) alors que 8100 texels de vitesse sont hors neutre dont 114 à 3 px et plus.
- **Conséquence si l'hypothèse est juste** : FSR reçoit un mouvement trop grand de 2 à 4 fois aux fréquences élevées, et un mouvement non nul sur des images où rien n'a bougé. L'effet visible n'a pas été montré (essai `p4r`).
- **Limites** : un seul relevé en course, caméra quasi immobile (déplacement du décor 0,01 px), 2B qui bouge ses membres, minimum peu marqué, appariement par blocs sans interpolation.
- **Essai qui trancherait** : le même relevé avec le jeu limité à 60 images par seconde. Si le minimum passe à k = 1, l'hypothèse est juste et la vitesse doit être ramenée au temps entre deux images. Le jeu n'est pas limité par le plugin aujourd'hui.
