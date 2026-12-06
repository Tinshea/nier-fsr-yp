# Menu en jeu de NAMS (SDK 0x40001)

Réglage ajouté : Settings > Screen (NAMS) > Anti-Aliasing > **FSR 3.1** (On/Off).
Vérifié en jeu le 2026-12-05 : affichage, changement, enregistrement, relecture au redémarrage,
fichiers `nams\*.toml` inchangés.

## Structure (adresses relatives à la base de NAMS.exe)

- Libellés : TOML embarqué à `0x6b5b28` (`0xd001` octets), lu par la fonction `0x48212a`
  (`lea` en `0x482140`, longueur en `0x48214f`). Résultat : table de 24 octets en `0x808630`,
  indicateur « lu » en `0x808648` (3 = pas lu, 0 = lu).
- Fiche d'une ligne, `0x50` octets : `+00` type de widget, `+10` nom, `+18` longueur, `+20` lire,
  `+28` écrire, `+30` décrire pour le fichier, `+38`/`+40` conditions, `+48` numéro de libellé
  (`u32` état, `u16` numéro).
- Méthodes des fiches : table à `0x6b5ad8` (nom, libellé, type, lire, écrire, blocage, disponible).
- Page « Anti-Aliasing » : fonction `0x419067`, pointeur modifiable en `0x808590`, lignes à `0x804be8`.
- Valeur d'une liste On/Off : **0 = On, 1 = Off**.

## Pièges rencontrés

- NAMS construit tout son menu **avant** de charger les plugins : il faut inscrire la ligne après coup
  avec la fonction d'inscription de NAMS (`0x481328`) sur une page ne contenant que notre ligne.
- Avant la première lecture, `0x808630` contient la **fonction** de lecture. Remettre l'indicateur à 3
  fait exécuter les données : plantage du 2026-12-05 19:50. On relit dans un tampon puis on remplace.
- La fiche copiée de FXAA emporte son numéro de libellé : le remettre à l'état 3.
- Notre « écrire » remplace celui de NAMS : sinon il ajouterait notre clé dans ses fichiers.

Le plugin vérifie les octets de toutes ces adresses ; après une mise à jour de NAMS qui les déplace,
il n'ajoute rien et l'écrit dans `nier_fsr.log`. La valeur est dans le fichier partagé avec le launcher (voir plus bas).

## Test hors jeu

`cmake -B build -DNAMS_EXE=<chemin>` puis `build.ps1`. Le test charge NAMS.exe sans le démarrer,
exécute son lecteur de libellés et son inscription (en lui fournissant le TLS et en ignorant les
enregistrements de fin de programme).

## Deux lignes (2026-12-05)

`nier_fsr` (« FSR ») et `nier_fsr4` (« FSR 4 », Off = FSR 3.1). Le compteur d'identifiants de NAMS
avance de 2. Réglages : `nier_fsr.settings.json` = `{"fsr": true, "fsr4": true}` ; clé absente = true.
Affichage et changement vérifiés en jeu.

## Listes et page complète (2026-12-05)

- Fiche de type liste : `+00` = 1, `+08` = nombre de choix ; « lire » renvoie le numéro du choix ;
  libellés dans `[clé.labels]` (`all = [...]`).
- Notre page : FSR, FSR 4, FSR Sharpness (0 à 100 %), puis la fiche `render_scale` de NAMS (`0x8048d0`)
  réutilisée telle quelle : c'est NAMS qui l'enregistre. Plus de fichier `nier_fsr_nettete.txt`.

## Réglages dans le launcher YP (2026-12-06)

`settings/nier_fsr.config.json` décrit `fsr`, `upscaler`, `sharpness`, `frame_generation` à NAMS (validé par
`NAMS.exe config schema/set/validate`). Fichier partagé : `<jeu>\nams\_internal\nier_fsr.json`, écrit par NAMS
(seulement les valeurs réglées) et par le menu du jeu ; relu toutes les 60 images. Il remplace
`plugins
ier_fsr.settings.json`. L'échelle de rendu est déjà un réglage de NAMS (`lodmod.render_scale`).

À vérifier : affichage dans la fenêtre du launcher, et chemin trouvé en jeu (ligne « menu : réglages dans »).

## Masque réactif et vitesse des objets (2026-12-06)

Deux lignes de plus (7 au total, 12 lignes sur la page) et deux clés dans `nier_fsr.json` / le descripteur :
`reactive_mask` (`auto`, `on`, `off`, défaut `auto` = actif avec FSR 3.1, coupé avec FSR 4) et `object_velocity`
(booléen, défaut `false`, demande l'option Blur du jeu). Les deux demandent un redémarrage : la vitesse est
décidée à la création des pipelines ; le masque est lu en cours de partie, mais la version FSR peut changer.
Les fichiers `nier_fsr_p3.flag` et `nier_fsr_p4.flag` restent valables (ils forcent l'activation, pour les essais) ;
`trial.ps1` écrit `reactive_mask` à `off` sauf avec `-P3`, pour que les essais gardent leur état d'avant le menu.
Vérifié hors jeu : 17 tests, descripteur accepté par `NAMS.exe config validate` et visible dans `config schema`
(`plugins.nier_fsr.reactive_mask`, `plugins.nier_fsr.object_velocity`). **Affichage en jeu non encore vérifié.**
