# nier-fsr-yp : FSR 3.1 / FSR 4 pour NieR:Automata (NAMS / YoRHa Protocol)

Plugin `nier_fsr.dll` pour **NieR:Automata** (D3D12), chargé par **NAMS / YoRHa Protocol**. Il ajoute :

- **l'agrandissement (upscaling)** AMD FSR 3.1.4 ou FSR 4 (4.1.2 apporté par le pilote AMD), avec les modes
  Native AA, Quality, Balanced, Performance et Ultra Performance ;
- **l'anticrénelage Native AA** (FSR à la résolution de l'écran) ;
- **la génération d'images** (frame generation) d'AMD ;
- un réglage « NieR FSR » dans le menu de NAMS et dans le launcher YP.

Le projet suit une règle : **respecter la documentation d'AMD sans écart**, en plaçant FSR là où AMD le demande
(avant le bloom, la profondeur de champ et l'interface), avec les entrées qu'elle exige (profondeur, vecteurs
de mouvement, jitter, décalage de mipmap, masque réactif). La spécification complète et ses règles sont dans
[`SPEC_AMD.md`](SPEC_AMD.md) (et [`SPEC.md`](SPEC.md) pour le contexte de départ).

> **État : travail en cours, pas de version prête à l'emploi.** P0 à P2 sont faites, P3 est commencée.
> Le plugin a été essayé sur une seule machine (RX 7700 XT, écran 2560x1440) et surtout dans une seule scène
> (le camp de la Résistance). Voir « Ce qui n'est pas vérifié » plus bas.

## Avancement par phase

| Phase | Objet | État |
|---|---|---|
| **P0** | Mesures de référence avant travaux (FPS, coût de FSR, captures) | Faite. [`notes/reference.md`](notes/reference.md) |
| **P1** | Inventaire du rendu : passes, shaders, constantes, textures | Faite. Outil `-Inventory`, [`notes/passes.md`](notes/passes.md) |
| **P2** | Rendu dans une zone réduite du coin haut-gauche, FSR agrandit cette zone | Faite, avec points ouverts. [`notes/p2_bilan.md`](notes/p2_bilan.md) |
| **P3** | Masque réactif pour les effets transparents | **En cours** : génération en jeu fonctionnelle, effet visible pas encore jugé |
| P4 | Vecteurs de mouvement des objets (pas seulement de la caméra) | Pas commencée |
| P5 | Image sans interface pour la génération d'images | Pas commencée |
| P6 | Audit final (liste de contrôle d'AMD, mesures, nettoyage) | Pas commencée |

Chaque phase se termine par : compilation, tests, essai en jeu si le rendu change, mise à jour des notes,
commit, et un rapport qui dit ce qui marche, ce qui n'est **pas** vérifié, et les mesures.

### P2 en bref : rendre moins de pixels

Le jeu dessine désormais sa scène dans le **coin haut-gauche** de ses cibles pleine taille (la zone est réduite
du ratio du mode : 1,0 / 1,5 / 1,7 / 2,0 / 3,0). FSR lit cette zone et produit l'image à la résolution de
l'écran. Pour que cela marche, il a fallu :

- réduire les viewports et scissors des passes concernées ;
- **retoucher les pixel shaders du jeu** qui lisent l'écran avec des coordonnées 0 à 1 (11 passes simples, deux
  flous de peau, l'occlusion ambiante, le brouillard volumétrique) : les lectures sont multipliées par l'échelle
  de la zone. Les shaders DXBC (modèle 5) sont réécrits avec leur empreinte recalculée
  ([`src/capture/shader_patch.*`](src/capture/shader_patch.cpp), outil Python équivalent dans
  [`tools/dxbc/`](tools/dxbc)) ;
- remplacer le vertex shader du **masque d'ombres**, en DXIL (modèle 6), précompilé pour les ratios prévus ;
- appliquer le **décalage de mipmap** `-log2(ratio) - 1`, même en Native AA, et allonger le cycle de jitter selon
  le ratio.

L'ancien chemin d'agrandissement (agrandissement de l'image finale par `render_scale`) a été **retiré**. Avec une
échelle de rendu de NAMS inférieure à 1, un mode FSR est ignoré (et le journal le dit).

### P3 en bref : masque réactif

FSR ne sait pas deviner où sont les effets transparents (fumée, étincelles, particules), qui n'écrivent ni
profondeur ni mouvement. AMD recommande de lui fournir un masque. Le plugin :

1. repère le **début des transparents** : le premier dessin avec mélange sur la scène après la « copie de la
   scène » du jeu ([`src/fsr/transparents.*`](src/fsr/transparents.cpp)) ;
2. **copie la scène** à cet instant dans une texture du plugin ;
3. demande à FidelityFX de **générer le masque** (`ffxDispatchDescUpscaleGenerateReactiveMask`, valeurs de
   l'exemple d'AMD) d'après cette copie et la scène complète, et le passe à FSR.

Activation actuelle : fichier `nier_fsr_p3.flag` présent au lancement (option `-P3` des scripts d'essai).

## Mesures (camp de la Résistance, 2560x1440, à l'arrêt, génération d'images coupée)

FPS calculées sur 10 secondes, jeu natif sans FSR : environ 111 FPS.

| Mode | Ratio | FSR 4 | FSR 3.1 |
|---|---|---|---|
| Native AA | 1,0 | 113 | 126 |
| Quality | 1,5 | 136 | 171 |
| Balanced | 1,7 | 141 | 180 |
| Performance | 2,0 | 146 | 190 |
| Ultra Performance | 3,0 | 154 | 204 |

- **Coût de FSR :** environ 2,3 ms en FSR 4, 0,6 à 1,3 ms en FSR 3.1. FSR 4 coûte presque la même chose à tous
  les ratios, FSR 3.1 beaucoup moins.
- **Contre l'ancien chemin** (échelle 0,75, ratio 1,33) : aucune perte de plus de 10 % ; Native AA est égal ;
  Quality gagne 9 % en FSR 4 et reste à égalité en FSR 3.1.
- **Bruit de mesure :** avec le benchmark intégré, trois lancements identiques varient de moins de 1 FPS en
  moyenne (voir [`notes/benchmark.md`](notes/benchmark.md)).
- **Génération d'images :** fonctionne avec la zone réduite sans blocage.
- **Vérificateur d'AMD** (FSR 3.1, `FFX_UPSCALE_ENABLE_DEBUG_CHECKING`) : aucun avertissement sur 4 lancements.
- **6 Alt+Tab** consécutifs sans blocage (FSR 3.1 et FSR 4).
- **Masque réactif (P3) :** +0,06 ms pour FSR 3.1 Quality, 1500 masques générés sur 1500 images.

## Ce qui n'est pas vérifié

À lire avant de croire quoi que ce soit ci-dessus :

- **Une seule scène** (le camp). Aucun combat, aucune cinématique, aucun autre lieu.
- **Netteté en mouvement** : non évaluée. À Quality, la finesse mesurée sur capture fixe est 9 à 11 % plus basse
  qu'à l'ancien chemin 0,75, mais le ratio n'est pas le même (1,5 contre 1,33) ; aucun mode n'a le même ratio.
- **Effet du masque réactif** sur les traînées : non jugé (le camp a peu de transparents).
- **FSR 4 avec le vérificateur d'AMD** : il refuse de tourner. Seul FSR 3.1 est contrôlé.
- **Bords de la zone réduite** : les flous lisent un peu au-delà du bord, dans des pixels jamais dessinés.
- **Gain à Quality** : environ 1,1 ms de plus que prévu (ombres et géométrie ne rétrécissent pas). Reste ouvert.
- **`render_scale` 0,75 de NAMS** : depuis le retrait de l'ancien chemin, le jeu demande alors une image
  1920x1080 qu'il étire lui-même. Un mode FSR avec `render_scale = 1` est la voie prévue.
- **Passes après le bloom** (profondeur de champ, flou de mouvement, anticrénelage du jeu), passe de calcul
  `3d6ebaa8` : jamais observées / sans effet constaté.
- **Défaut connu hors FSR** : le test du menu plante environ 1 fois sur 40, cause inconnue.

## Installer et compiler

Prérequis : Windows, Visual Studio (MSVC, x64), CMake, Python 3, PowerShell, NAMS / YoRHa Protocol Launcher, et
pour FSR 4 une carte AMD avec un pilote récent.

```powershell
python -I tools/fetch_ffx.py     # télécharge FidelityFX SDK 1.1.4 dans third_party/ (non versionné)
./build.ps1                      # configure, compile, lance les tests
./install.ps1                    # copie la DLL, le descripteur de réglages et FidelityFX dans les plugins de NAMS
```

`install.ps1` refuse de tourner si `NAMS.exe` est lancé, et sauvegarde la DLL précédente dans `backup/`.
Le chemin du launcher est un paramètre de `install.ps1` (`-Launcher`).

Réglages (menu de NAMS, launcher YP, ou `nams/_internal/nier_fsr.json`) : FSR on/off, version (FSR 3.1 ou
FSR 4), **mode** (Native AA, Quality, Balanced, Performance, Ultra Performance), netteté, génération d'images.
Pour un mode FSR, laisser l'**échelle de rendu de NAMS à 1**.

Fichiers drapeaux d'essai (dans le dossier du plugin, lus au lancement ou en direct selon le cas) :
`nier_fsr_p3.flag` (masque réactif), `nier_fsr_debugcheck.flag` (vérificateur d'AMD, FSR 3.1),
`nier_fsr_upscale_debug.flag` (vue de débogage d'AMD), `nier_fsr_inventory.flag` et `nier_fsr_passtime.flag`
(relevés de P1).

## Outils d'essai

Tout est dans [`tools/`](tools) et [`tools/trial/`](tools/trial) ; les sorties vont dans `tools/trial/out/`
(non versionné). Le script principal, [`trial.ps1`](tools/trial/trial.ps1), **prend le contrôle du jeu** :
lance NAMS, charge une sauvegarde, envoie des touches, capture l'écran, ferme, puis restaure les réglages.

- il copie les sauvegardes avant et vérifie qu'elles sont identiques après ;
- il n'envoie rien si la fenêtre du jeu n'est pas au premier plan ;
- il ne sauvegarde jamais la partie ;
- en cas de blocage du jeu, il relève les piles de threads avant de le fermer.

Options : `-Mode`, `-Scale`, `-Fsr4`, `-Fg`, `-Bench` (benchmark : temps de chaque image, 1 % bas, à-coups),
`-Inventory` / `-Passtime` (inventaire et temps GPU par passe), `-Skip` (ignorer des shaders pour trouver une
cause), `-Check` (vérificateur d'AMD), `-Views` (vue de débogage d'AMD), `-P3`, `-AltTab`.
[`tools/passes.py`](tools/passes.py) analyse les relevés d'inventaire.

## Organisation du dépôt

| Dossier | Contenu |
|---|---|
| `src/entry` | Point d'entrée du plugin et interface avec NAMS |
| `src/hooks` | Interceptions D3D12 (device, command lists, swap chain) |
| `src/capture` | Suivi des passes du jeu, inventaire, retouche de shaders, temps GPU par passe |
| `src/fsr` | Zone réduite (`region`), jitter, mip bias, FSR (`upscaler`), déclenchement (`control`), génération d'images, masque réactif (`transparents`) |
| `src/camera`, `src/view`, `src/menu`, `src/present`, `src/diag` | Caméra, vue de contrôle, ligne de menu, enveloppe de swap chain, journal et benchmark |
| `tests/` | 17 tests (`ctest`), dont des essais sur le vrai FidelityFX et sur de vrais shaders |
| `notes/` | Journal technique : passes du jeu, mesures, ABI de NAMS, notes d'AMD (`notes/amd/`) |
| `tools/` | Scripts d'analyse et d'essai |
| `settings/` | Descripteur des réglages lu par NAMS |

## Documents à lire

- [`SPEC_AMD.md`](SPEC_AMD.md) : spécification courante, règles et critères de réussite de chaque phase.
- [`notes/passes.md`](notes/passes.md) : tout ce qui a été appris sur le rendu du jeu, passe par passe.
- [`notes/p2_bilan.md`](notes/p2_bilan.md) : bilan de P2 avec les points ouverts.
- [`notes/reference.md`](notes/reference.md), [`notes/benchmark.md`](notes/benchmark.md) : mesures.
- [`notes/amd/`](notes/amd) : extraits de la documentation et du code d'AMD utilisés comme référence
  (propriété d'AMD, sous leurs licences d'origine).

## Avertissements

- Plugin non officiel, **sans lien avec Square Enix, PlatinumGames, AMD ou les auteurs de NAMS / YoRHa Protocol**.
  À utiliser avec **sa propre copie** du jeu.
- Une erreur dans le plugin peut figer le jeu (NAMS le détecte : « Heartbeat Flatline »). Les sauvegardes du jeu
  ne sont jamais modifiées par les outils d'essai, mais sauvegardez-les avant de tester.
- FidelityFX SDK (MIT) n'est **pas** redistribué ici : `tools/fetch_ffx.py` le télécharge depuis le dépôt
  officiel d'AMD et vérifie son empreinte.
