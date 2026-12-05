# ABI des plugins NAMS (désassemblage, 2026-12-05, YP 4.0.1)

## Constaté dans le binaire

Exports de `yorha_protocol.dll` : `nams_first_party_entry` = RVA `0x97b3ff`, `nams_plugin_entry` = RVA `0x9a7128`.

`const PluginTable* nams_plugin_entry(const Host* host)`

- Côté YP : `host+0x00` taille >= `0x50`, `host+0x04` == 1, `host+0x08` >= `0x200`. Retour `0` = échec.
- Côté NAMS (chargeur vers `0x14051d017`) : copie `min(table.size, 0x1D8)` octets dans un tampon à zéro, puis vérifie
  `+0x04` == 1, `+0x08` <= `0x200`, `+0x0C` différent de 1 et 2, `+0x10` == 0.
- Un retour `0` produit le message « This mod's plugin returned no plugin table to NAMS ».
- La structure hôte publique est à `0x140817048` (remplie à l'exécution, `0x50` octets).
- Ensuite NAMS cherche `nams_first_party_entry` et l'appelle avec la constante `0x36f240b679ccb0a5`.

## Table lue en mémoire (`tools/plugin_table.py`, jeu en cours)

`yorha_protocol` : `+0x00` taille `0x1D8`, `+0x04` 1, `+0x08` `0x200`, `+0x18` `"yorha_protocol"`,
`+0x20` `"1.0.0"`, `+0x28` valeur 6 (sens inconnu), puis des pointeurs de fonctions à `+0x30`,
`+0x40`..`+0x68`, `+0xA8`, `+0xC0`, `+0x108`, `+0x160`, `+0x168`, `+0x1C8` (les autres sont nuls).

Une table sans nom à `+0x18` fait planter NAMS au démarrage (`strlen(NULL)`, constaté le 2026-12-05).

`+0x28` : nombre de threads demandé. Avec `0`, le journal affiche
`Set thread count to 0 as minimum requested by plugins (was 6)` et le jeu se ferme au démarrage, sans
crashdump (constaté le 2026-12-05). On demande `6`, comme YP.

## À vérifier (phase 1)

- Sens de chaque pointeur de fonction, et quel « thread count » règle `+0x28`.
- Sens des champs de la structure hôte entre `+0x10` et `+0x50`.

## Réglages d'un plugin tiers (phase 1, 2026-12-05)

- NAMS lit `bins\plugins\<plugin>.config.json` (**vérifié** avec `NAMS.exe config schema` : `plugins`, `plugin_errors`).
  Le code mentionne aussi `nams\_internal\config_schema\<plugin>.json` (pas essayé).
- Le nom du fichier doit être égal au champ `plugin`. `store.path` est relatif au dossier `nams`.
- Identifiant obtenu : `plugins.nier_fsr.debug_overlay`.
- **À vérifier en jeu** : apparition dans l'onglet NAMS du menu Options.

### Résultat en jeu (2026-12-05)

- L'utilisateur ne voit le réglage ni dans le menu du jeu ni dans le launcher YP.
- NAMS embarque la définition de ses lignes de menu (libellés TOML `[render_scale.name]`, `[fps_limit.name]`…,
  environ 42 Ko) : aucune mention de plugin. **[HYPOTHÈSE forte]** le menu en jeu est une liste fixe de réglages
  natifs, et un descripteur tiers n'y ajoute rien.
- Pas encore confirmé : que l'utilisateur voie l'onglet NAMS lui-même (capture demandée).

## Interception D3D12 (vérifié en jeu, 2026-12-05)

- Hooks IAT de `NAMS.exe` + vtables : device, queue, swap chain 2560x1440 `R8G8B8A8_UNORM`, 4 tampons, Present.
- Textures de rendu créées au démarrage, toutes « committed », **aucune nommée** par `SetName`.
- En 2560x1440 : R11G11B10F (54), RGBA8 (20), D24S8 (6), R32F (6), R8 (2). Pas de RG16F à cette taille.
