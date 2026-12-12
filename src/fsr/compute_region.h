// Deux calculs du jeu, réduits à la zone de rendu et réécrits (notes/bench/b4.md, « Game compute over the whole
// screen » et « Reflection probes and local lights ») : avec un mode FSR, la scène n'est dessinée que dans le coin
// supérieur gauche des cibles pleine taille (P2), mais le choix des deux sondes de reflet les plus proches de chaque
// pixel (cs 11e63974, groupes 32x18) et le tri des lumières par tuile (cs 3d6ebaa8, groupes 32x30) travaillent sur
// tout l'écran et calculent la position de chaque pixel comme si la scène le remplissait.
// - Leur nombre de groupes est ramené à ce qui couvre la zone ; le reste de l'écran n'est lu par personne.
// - Une version corrigée (compute_shaders.h) calcule la position pour la zone. Elle est préparée sur un fil à part ;
//   d'ici là, le shader du jeu sert.
// - Les sondes utilisent, même sans FSR, une version au résultat identique mais plus rapide : elle remplace le code
//   du jeu à la création du pipeline, donc sans coût par image ni interception.
// Fichiers drapeaux, pour comparer, en jeu : nier_fsr_fullcompute.flag (tout l'écran, shaders du jeu),
// nier_fsr_gamecompute.flag (zone réduite, mais shaders du jeu).
#pragma once

#include <d3d12.h>
#include <d3dcommon.h>
#include <wrl/client.h>

namespace compute_region {

using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);

// Crée le pipeline de calcul demandé par le jeu, avec la version rapide s'il y en a une, et retient les deux calculs
// connus. `create` est la fonction d'origine du device.
HRESULT create_pipeline(ID3D12Device* device, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** pipeline,
                        CreateFn create);

// Pipeline déjà créé avec le code du jeu (relevé des passes, qui doit voir le jeu tel quel).
void on_pipeline(ID3D12Device* device, ID3D12PipelineState* pipeline, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
                 CreateFn create);

// Avant un Dispatch du jeu : réduit x et y si c'est l'un des deux calculs, dans la zone de rendu. Renvoie le pipeline
// à lier à la place de celui du jeu pour ce seul Dispatch, ou nul.
ID3D12PipelineState* adjust(const void* pipeline, UINT& x, UINT& y);

}  // namespace compute_region
