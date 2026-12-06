# Benchmark maison

Pour comparer deux versions du plugin ou deux réglages dans les mêmes conditions.

## Lancer

`tools\trial\trial.ps1 -Name <condition> -Scale <0.75|1> -Fsr4 <true|false> -Fg <true|false> -Bench`

Trois segments à partir du point de chargement (camp de la Résistance) : **arret** (20 s), **rotation**
(caméra tournée de 2500 puis ramenée, 8 s), **course** (5 s avant, 5 s arrière). Le plugin enregistre le temps
de chaque image tant que `nier_fsr_bench.flag` existe (son contenu est le nom du segment) et écrit
`nier_fsr_bench.csv`. Hors segment, rien n'est mesuré. Résultat : `out\<condition>.bench.csv`, résumé comparé
au passage précédent de la **même condition** (`-Name` identique), historique dans `out\bench_history.csv`.

Mesures : FPS moyennes ; « 1 % bas » = 1000 / 99e centile du temps d'image ; « 0,1 % bas » = 99,9e centile ;
à-coups = images de plus du double de la médiane et d'au moins 12 ms. Avec la génération d'images, ce sont les
images **calculées** par le jeu (les générées ne sont pas comptées).

## Bruit de mesure (3 passages identiques, 0,75x, FSR 4, génération coupée, 2026-12-06)

| Segment | FPS moyennes | 1 % bas | 0,1 % bas | À-coups |
|---|---|---|---|---|
| arret | 127,9 – 128,6 | 98,2 – 102,0 | 90,7 – 96,9 | 0 |
| rotation | 113,2 – 113,3 | 83,9 – 85,3 | 68,0 – 73,9 | 0 |
| course | 125,6 – 126,2 | 93,5 – 95,9 | 81,8 – 88,4 | 1 |

À lire : un écart de **moins de 1 FPS en moyenne** ou de **quelques FPS sur le 1 % bas** n'est pas
significatif ; le 0,1 % bas bouge de ±7. Les trois segments sont répétables parce que les déplacements sont
courts. Ce bruit vaut pour ce parcours et cette machine ; une autre condition peut en avoir un autre.

## Limites

- Le camp seulement : pas de combat, de cinématique ni de zone lourde (il faudrait des sauvegardes placées
  ailleurs).
- Les entrées simulées ne sont pas exactement identiques d'un lancement à l'autre.
- La première tentative d'une série s'est arrêtée parce que Steam avait pris le premier plan ; le script ne
  touche à rien dans ce cas.
