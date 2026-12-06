// Agrandissement : quand le jeu dessine plus petit que sa fenêtre (lodmod.render_scale < 1), il reçoit une
// swap chain enveloppe avec des tampons intermédiaires à sa taille. La vraie swap chain suit la taille de la
// fenêtre, que le jeu ne fixe qu'après avoir créé son image. Juste avant l'affichage, l'intermédiaire est
// agrandi : par FSR s'il a été préparé pour cette image, sinon par un simple étirement (menus, chargements,
// FSR coupé). Fenêtre à la taille de rendu : simple copie.
//
// Une image demandée à la taille de l'écran n'est pas enveloppée.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace proxy {

// Vrai si l'image demandée est plus petite que la fenêtre, aux mêmes proportions, dans un format géré.
// `width`, `height` reçoivent la taille de la fenêtre.
bool display_size(HWND window, const DXGI_SWAP_CHAIN_DESC1& wanted, UINT& width, UINT& height);

// Même question par rapport à l'écran de la fenêtre : faut-il envelopper la swap chain qui se crée ?
bool candidate(HWND window, const DXGI_SWAP_CHAIN_DESC1& wanted);

// Remplace la vraie swap chain `*chain` par l'enveloppe. Faux : `*chain` est inchangée.
bool wrap(IDXGISwapChain1** chain, ID3D12CommandQueue* queue);

// Génération d'images : le plein écran exclusif demandé par le jeu devient un plein écran sans bordure. En
// exclusif, DXGI modifie la fenêtre depuis le thread d'affichage de FidelityFX et le jeu se fige quand on le
// réduit. À régler avant wrap().
void set_borderless(bool borderless);

// Appelé après chaque ResizeBuffers du jeu sur la swap chain suivie.
void set_resized_callback(void (*callback)(IDXGISwapChain*));

// Taille de rendu si l'agrandissement est en cours ; faux sinon.
bool active(UINT& render_width, UINT& render_height, UINT& display_width, UINT& display_height);

// Libère les références. La carte graphique doit avoir fini.
void shutdown();

}  // namespace proxy
