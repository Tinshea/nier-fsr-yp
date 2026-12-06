// Génération d'images FSR : la swap chain d'affichage est celle de FidelityFX, qui intercale une image
// calculée entre deux images du jeu et cadence l'affichage sur son propre thread.
//
// Elle ne se crée qu'à la création de la swap chain (réglage lu au démarrage) ; la génération se coupe et
// se remet ensuite en cours de partie. L'interface du jeu fait partie de l'image : elle est interpolée aussi.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

#include <mutex>
#include <string>

#include "fsr/upscaler.h"

namespace framegen {

// Chemin complet de amd_fidelityfx_dx12.dll.
void set_library(const std::wstring& path);

// Crée la swap chain de génération d'images à la place d'une swap chain ordinaire. Faux : rien n'a été créé.
bool create_swap_chain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND window,
                       const DXGI_SWAP_CHAIN_DESC1& desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                       IDXGISwapChain1** chain);

// Vrai pendant create_swap_chain, sur ce thread : la création interne ne doit pas être interceptée.
bool creating();

void set_enabled(bool enabled);

// Profondeur et mouvements de l'image en cours, à enregistrer dans la même command list qu'eux. Change le
// tas de descripteurs, le pipeline et la signature racine de calcul.
void prepare(const fsr::Prepared& inputs);

// Juste avant chaque présentation du jeu. Le verrou rendu se garde pendant la présentation : AMD interdit de
// préparer une image pendant qu'une autre est présentée.
std::unique_lock<std::recursive_mutex> present();

// Images pour lesquelles la génération a été demandée depuis le dernier appel.
unsigned take_generated();

// Appels de la fonction d'attente depuis le dernier appel (0 : FidelityFX ne l'utilise pas).
unsigned take_waits();

// Coupe la génération, attend l'affichage en cours et libère le contexte. La swap chain doit être libérée
// par son propriétaire avant release_swap_chain().
void stop();
void release_swap_chain();

}  // namespace framegen
