# Référence avant travaux (P0 de `SPEC_AMD.md`)

Mesures du 2026-12-06 (01:39 à 02:15), plugin au commit « P0 » (même rendu que `406f010` : seuls des
diagnostics ont été ajoutés). À comparer après chaque phase.

## Conditions

- RX 7700 XT, pilote 32.0.32029.2010. Écran du jeu : 2560x1440, 240 Hz.
- `lodmod.toml` : `fps_limit = 240`, `fxaa = false`, `shadow_resolution = 8192`,
  `bloom_reference_height = 2160`. Options du jeu : celles de l'utilisateur, non relevées ce jour.
- Camp de la Résistance, point de chargement, netteté FSR 50 %.
- `render_scale` 0,75 = rendu 1920x1080, agrandi par FSR sur l'image finale (ancien chemin).
  `render_scale` 1 = Native AA.
- FSR 4 = 4.1.2 (pilote), FSR 3.1 = 3.1.4. Version vérifiée dans le journal de chaque essai.

## Cadence, coût, finesse (à l'arrêt, 30 s avant la première capture)

| render_scale | FSR | génération | FPS calculées | FPS affichées | coût FSR (préparation + FSR + recopie) | finesse |
|---|---|---|---|---|---|---|
| 0,75 | 4 | non | 125 | 125 | 2,49 ms (0,06 + 2,42 + 0) | 22,35 |
| 0,75 | 4 | oui | 111 | 222 | 2,65 ms (0,15 + 2,50 + 0) | 22,23 |
| 0,75 | 3.1 | non | 171 | 171 | 1,01 ms (0,06 + 0,95 + 0) | 23,34 |
| 0,75 | 3.1 | oui | 132 | 264 | 1,09 ms (0,13 + 0,96 + 0) | 23,32 ou 15,17 (voir plus bas) |
| 1 | 4 | non | 110 | 110 | 2,63 ms (0,10 + 2,49 + 0,04) | 20,49 |
| 1 | 4 | oui | 89 | 178 | 2,93 ms (0,29 + 2,60 + 0,04) | 20,48 |
| 1 | 3.1 | non | 125 | 125 | 1,64 ms (0,10 + 1,50 + 0,04) | 26,66 |
| 1 | 3.1 | oui | 97 | 194 | 1,88 ms (0,29 + 1,55 + 0,04) | 26,00 |

- « FPS calculées » : lignes `Present :` du journal. « Affichées » avec génération : le double (1500 images
  intercalées sur 1500) ; l'overlay concorde. Au-delà de 240, l'écran ne peut pas tout montrer.
- À-coups à l'arrêt : 0 ou 1 par tranche de 10 s.
- Le coût ne compte pas la génération d'images elle-même (thread et command lists d'AMD).
- **Finesse** : `tools/trial/detail.ps1` sur la capture entière (écart entre pixels voisins). Ne se compare
  qu'à point de vue égal ; 2B bouge un peu d'une capture à l'autre, et le bruit compte comme du détail
  (un chiffre plus haut n'est pas forcément « plus beau »). `motion.ps1` n'a pas servi : ses copies d'images
  n'existent que dans l'ancien chemin d'agrandissement, que P2 supprime.

## Captures

Dans `tools/trial/out/` (non versionné) : `p0_s<échelle>_fsr<4|31>_fg<on|off>.png` (arrêt),
`_rotation.png`, et dans le dossier du même nom `normal_course.png`, `normal_apres.png`,
`generees_course.png`, `generees_apres.png` (images générées seules). Les `normal_*` partent du même point
d'un essai à l'autre ; les `generees_*` non (second parcours, à la suite du premier) : elles servent à
chercher des défauts, pas à comparer deux essais.

Les 8 essais : aucune capture regardée ne montre d'image noire, décalée ou coupée ; sauvegardes identiques
après chaque essai. Un neuvième essai a été interrompu par un Alt+Tab de l'utilisateur et refait.

## Observations

- **FSR 3.1, 0,75x, génération active** : deux captures à l'arrêt (`_fgon.png`, `_fg_resets.png`) sont
  nettement plus douces (finesse 15,2 au lieu de 23,3), grain des murs lissé sur toute l'image ; une
  troisième, quelques secondes plus tard, est aussi nette que sans génération. Hypothèse **non vérifiée** :
  les captures douces sont des images générées, la droite une image calculée. Pas vu avec FSR 4 ni en
  Native AA. À trancher avec la capture `_fgonly.png` (`trial.ps1 -Views -Fg true`) et à revoir après P2.
- À 0,75x, un halo entoure l'écran bleu du camp ; il n'y est pas à 1x (captures `normal_course.png`). Les
  lueurs sont calculées à la résolution de rendu : à revoir après P2, qui les remet en pleine résolution.

## Vues de débogage d'AMD

Fichiers à créer dans le dossier des plugins (relus toutes les 60 images, notés dans le journal) :

| Fichier | Effet | Vérifié en jeu |
|---|---|---|
| `nier_fsr_upscale_debug.flag` | `FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW` | oui en FSR 3.1 ; **FSR 4 la refuse** (code 6) |
| `nier_fsr_fg_debug.flag` | `FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW` | oui |
| `nier_fsr_fg_tearlines.flag` | `..._DRAW_DEBUG_TEAR_LINES` | **non** : drapeau lu, barres pas vues sur la capture |
| `nier_fsr_fg_resets.flag` | `..._DRAW_DEBUG_RESET_INDICATORS` | **non** : ne s'affiche qu'à une remise à zéro |

Les barres et indicateurs ne sont dessinés que sur les images générées : une capture peut tomber sur une
image calculée. Quand FSR 4 refuse la vue de débogage, le plugin relance sans elle et l'écrit dans le
journal (sans cela, FSR restait coupé jusqu'au redémarrage).

## Outils

`tools/trial/reference.ps1` refait les 8 essais (environ 35 minutes, reprend après un arrêt ; effacer ou
renommer les captures `p0_*` pour tout refaire, **ne pas** écraser la référence). `trial.ps1` copie les
sauvegardes avant, les compare après, et écrit `out/<nom>.txt` (mesures) et `out/<nom>.log` (journal).
