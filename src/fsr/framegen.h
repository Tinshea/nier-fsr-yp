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
// Horodatage du temps par passe avant la préparation (capture/passtime.h) ; nul par défaut.
void set_work_marker(void (*marker)(ID3D12GraphicsCommandList*, const char*));

// Juste avant chaque présentation du jeu. Le verrou rendu se garde pendant la présentation : AMD interdit de
// préparer une image pendant qu'une autre est présentée.
std::unique_lock<std::recursive_mutex> present();

// Images pour lesquelles la génération a été demandée depuis le dernier appel.
unsigned take_generated();
// Total depuis le lancement, jamais remis à zéro (benchmark).
unsigned long long generated_total();

// Appels de la fonction d'attente depuis le dernier appel (0 : FidelityFX ne l'utilise pas).
unsigned take_waits();

// P5 : image sans interface (méthode « HUDLess » d'AMD), seulement si nier_fsr_p5.flag existe au lancement.
// Vrai si une texture est prête à recevoir la copie (génération active, contexte créé).
bool hudless_wanted();
// Copie `image` (même taille et même format que la texture : R11G11B10F à la taille d'affichage, dans l'état
// `state`) dans la texture du plugin, sur la command list du jeu. Ne prend aucun verrou : le crochet qui l'appelle
// tourne aussi sur les threads de FidelityFX. Faux : rien n'a été copié.
bool capture_hudless(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES state);
// Images où la texture a été transmise à FidelityFX depuis le dernier appel.
unsigned take_hudless_passed();
// Avant la présentation : convertit l'image sans interface copiée pendant cette image (voir fsr/hudless.h).
void submit_hudless(ID3D12CommandQueue* queue);

// Vrai si l'affichage passe par la swap chain de FidelityFX.
bool has_swap_chain();
// Surface d'interface (alpha prémultiplié, état lecture pixel et calcul) que FidelityFX compose sur les images
// calculées comme sur les autres, sans l'interpoler. Pour l'image suivante ; nul : plus de surface. Sous le verrou
// de present().
void set_overlay(ID3D12Resource* ui);

// Coupe la génération, attend l'affichage en cours et libère le contexte. La swap chain doit être libérée
// par son propriétaire avant release_swap_chain().
void stop();
void release_swap_chain();

}  // namespace framegen
