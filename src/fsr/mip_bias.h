// Netteté des textures en agrandissement : le jeu choisit ses niveaux de mipmap pour la taille de rendu,
// donc trop flous pour l'image agrandie. On décale ce choix dans les samplers de textures répétées
// (recommandation AMD : log2(rendu / affichage) - 1). Sans agrandissement, rien n'est touché.
#pragma once

#include <d3d12.h>

namespace mip_bias {

float for_widths(unsigned render_width, unsigned display_width);

// Même formule d'après le ratio d'agrandissement, appliquée aussi à 1,0 (Native AA : -1).
float for_ratio(float ratio);

// Décalage appliqué aux samplers et signatures racine créés ensuite. 0 : aucun.
void set(float bias);

// Change le décalage en cours de partie : les samplers déjà créés par le jeu sont réécrits (mêmes emplacements),
// ceux créés ensuite le reçoivent aussi. Les samplers fixes des signatures racine gardent le décalage de départ.
void set_live(float bias);

// Appelé pour chaque signature racine créée : la case est accrochée ici, un second accrochage serait ignoré.
void set_root_observer(void (*observer)(const void* signature, const void* data, size_t size));

// Accroche CreateSampler et CreateRootSignature du device.
void install(ID3D12Device* device);

// Modifie un sampler de texture répétée et filtrée. Faux : ce n'en est pas un, ou aucun décalage.
bool adjust(D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE u, D3D12_TEXTURE_ADDRESS_MODE v, float max_lod,
            float& lod_bias);

struct Counts {
    unsigned samplers = 0;         // samplers ajustés
    unsigned static_samplers = 0;  // samplers fixes de signatures racine ajustés
};
Counts counts();

}  // namespace mip_bias
