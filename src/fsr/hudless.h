// P5 : image sans interface pour la génération d'images (méthode « HUDLess » d'AMD).
// FidelityFX n'accepte cette image que dans le format de la swap chain (R8G8B8A8), alors que le jeu dessine son
// interface dans une cible R11G11B10F. L'image est donc copiée telle quelle pendant l'image du jeu (même format),
// puis convertie par notre propre command list, soumise juste avant la présentation.
#pragma once

#include <d3d12.h>

namespace hudless {

// Crée les textures (taille d'affichage) et le dessin de conversion. `buffers` : 1, ou 2 si la génération travaille
// en asynchrone (la texture donnée à FidelityFX alterne alors d'une image à l'autre). Faux : rien n'est utilisable.
bool create(ID3D12Device* device, UINT width, UINT height, UINT buffers);
// Attend la fin des conversions en cours et libère tout.
void destroy();
// Texture R8G8B8A8 de l'image numéro `frame` à donner à FidelityFX, au repos en NON_PIXEL_SHADER_RESOURCE ; nulle si
// rien n'est créé.
ID3D12Resource* output(unsigned long long frame);
// Sur la command list du jeu : copie `image` (R11G11B10F, taille d'affichage, dans l'état `state`). Aucun verrou.
bool record_copy(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES state);
// Avant la présentation de l'image `frame` : convertit la copie de cette image, s'il y en a une. Vrai : la texture est à jour.
bool convert(ID3D12CommandQueue* queue, unsigned long long frame);

}  // namespace hudless
