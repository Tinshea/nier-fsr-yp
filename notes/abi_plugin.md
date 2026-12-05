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

## À vérifier (phase 1)

- NAMS accepte une table dont tous les champs après `+0x14` sont nuls (à confirmer en jeu, phase 0).
- Sens des champs de la table (callbacks, réglages) et de la structure hôte entre `+0x0C` et `+0x50`.
