// Recherche, avec pass_cost : pendant une mesure, remplace le pixel shader de pipelines du jeu par un autre, pour
// séparer le travail des pixels de celui de la géométrie (shader plat) ou mesurer un shader allégé avant de l'adopter.
// Note aussi dans le journal la longueur des listes de lumières du jeu (vues structurées de 48 et 80 octets).
//
// Actif seulement si nier_fsr_passswap.flag est présent au lancement. Son contenu : les débuts d'empreinte des pixel
// shaders dont les pipelines sont gardés en copie (notes/bench/b4.md, « Material shader »). Sans lui, rien n'est
// intercepté ni copié. Les shaders de remplacement sont des .cso de nier_fsr_bench\, aux mêmes entrées et ressources.
#pragma once

#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace capture::pass_swap {

void on_device(ID3D12Device* device);
bool enabled();

// Pipeline créé par le jeu ; `print` : empreinte de son pixel shader.
void on_pipeline(ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t print);

struct Order {
    std::string prefix;  // début d'empreinte
    std::string file;    // nom du .cso dans nier_fsr_bench\ (lettres, chiffres, « _ », « - » et « . »)
};

// Crée sur un fil à part les pipelines de chaque série ; ready() devient vrai à la fin. Une seule préparation à la fois.
void prepare(std::vector<std::vector<Order>> sets);
bool ready();

// Branche la série `index` de la dernière préparation ; none() rend ceux du jeu.
void use(size_t index);
void none();

}  // namespace capture::pass_swap
