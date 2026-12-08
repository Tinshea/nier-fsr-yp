# P6 : mesures finales par mode (2026-12-08)

Parc d'attractions (sauvegarde rapide du point d'accès), 2560x1440, Radeon RX 7700 XT, `render_scale` 1.0,
vitesse des objets active (Blur forcé en mémoire), masque réactif selon le réglage par défaut. Chaque lancement :
chargement, 120 s d'attente (limite à 60 FPS après chargement), puis benchmark intégré (arrêt, rotation, course).
Script : `tools/trial/p6_modes.ps1`, résultats bruts : `tools/trial/out/p6m_*.bench.csv` et `.log`.

Les FPS sont ceux des images **rendues par le jeu** (appels à Present du jeu). Avec la génération d'images, chaque
image rendue est suivie d'une image générée (1500 intercalées sur 1500 à chaque relevé, 0 attente) : l'écran affiche
donc environ le double.

| Lancement | FPS moyens (arrêt / course) | 1 % bas | 0,1 % bas | pire (ms) | à-coups | coût FSR |
|---|---|---|---|---|---|---|
| FSR 4 Native AA, génération | 78,1 / 78,6 | 67,6 | 57,4 | 17,8 | 0 | 3,09 ms |
| FSR 4 Quality, génération | 92,5 / 93,3 | 77,5 | 63,0 | 24,2 | 1 | 2,61 ms |
| FSR 4 Balanced, génération | 92,5 / 93,7 | 81,1 | 63,6 | 16,1 | 0 | 2,72 ms |
| FSR 4 Performance, génération | 97,5 / 99,1 | 80,0 | 56,8 | 22,2 | 1 | 2,51 ms |
| FSR 4 Ultra Performance, génération | 98,9 / 100,4 | 85,7 | 77,5 | 15,6 | 0 | 2,58 ms |
| FSR 3.1 Native AA, génération | 84,9 / 84,9 | 71,9 | 48,4 | 27,8 | 1 | 1,98 ms |
| FSR 3.1 Quality, génération | 104,7 / 106,0 | 90,8 | 84,5 | 15,0 | 0 | 1,21 ms |
| FSR 3.1 Balanced, génération | 112,9 / — | 91,4 | 59,0 | 21,9 | 4 | 0,95 ms |
| FSR 3.1 Performance, génération | 113,4 / 115,2 | 95,2 | 74,0 | 14,6 | 0 | 0,93 ms |
| FSR 3.1 Ultra Performance, génération | 123,9 / 125,8 | 99,9 | 74,2 | 20,8 | 2 | 0,68 ms |
| FSR 4 Quality, sans génération | 107,6 / 110,9 | 93,8 | 63,2 | 615,5 | 1 | 2,44 ms |
| FSR 3.1 Quality, sans génération | 132,7 / 134,6 | 116,5 | 105,2 | 11,0 | 0 | 0,96 ms |

Colonnes 1 %, 0,1 %, pire et à-coups : segment « arrêt ».

## Constats

- La génération d'images coûte environ 14 % d'images rendues (FSR 4 Quality 108 → 93, FSR 3.1 Quality 133 → 105),
  mais double les images affichées : environ 185 et 210 images affichées par seconde.
- FSR 4 coûte 2,5 à 3,1 ms quel que soit le mode, FSR 3.1 0,7 à 2 ms ; à partir de Quality, FSR 4 gagne peu en
  descendant de mode (93 → 99 FPS), le coût fixe de FSR 4 domine.
- Le meilleur compromis mesuré est FSR 3.1 Quality avec génération (1 % bas 91, aucun à-coup) ; FSR 4 Quality avec
  génération reste au-dessus de 75 FPS rendus au 1 % bas.

## Limites (non vérifié ou imparfait)

- Le benchmark n'a pas reconnu tous les segments : rotation absente de 5 lancements, course absente de FSR 3.1 Balanced
  (un seul segment « arrêt » de 39 s). Les chiffres de ces lancements mélangent donc moins de mouvement.
- FSR 4 Quality sans génération : une image de 615 ms au segment arrêt (un seul à-coup isolé, cause non cherchée) ;
  les autres colonnes de ce lancement sont normales.
- Un seul lancement par mode : le bruit d'un lancement à l'autre est inférieur à 1 FPS sur la moyenne
  (`notes/benchmark.md`), mais il n'a pas été remesuré ici pour les 1 % et 0,1 %.
- La scène n'est pas celle des mesures de P2 (camp de la Résistance) : les chiffres ne sont pas comparables entre eux.
