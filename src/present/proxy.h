// Agrandissement : quand le jeu demande une image plus petite que sa fenêtre (lodmod.render_scale < 1),
// la vraie swap chain garde la taille de la fenêtre et le jeu reçoit des tampons intermédiaires à la
// taille demandée. Juste avant l'affichage, ils sont agrandis : par FSR s'il a été préparé pour cette
// image, sinon par un simple étirement (menus, chargements, FSR coupé).
//
// À la taille de la fenêtre ou au-dessus, tout passe tel quel.
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace proxy {

// Vrai si l'image demandée est plus petite que la fenêtre, aux mêmes proportions, dans un format géré.
// `width`, `height` reçoivent la taille à donner à la vraie swap chain.
bool display_size(HWND window, const DXGI_SWAP_CHAIN_DESC1& wanted, UINT& width, UINT& height);

// La vraie swap chain vient d'être créée à la taille d'affichage : le jeu doit la voir en
// `render_width` x `render_height`. Faux : rien n'a changé (il faut alors la recréer à la taille voulue).
bool attach(IDXGISwapChain1* chain, ID3D12CommandQueue* queue, UINT render_width, UINT render_height);

// Appelé après chaque ResizeBuffers du jeu sur la swap chain suivie.
void set_resized_callback(void (*callback)(IDXGISwapChain*));

// À appeler juste avant le vrai Present. Sans effet sur une autre swap chain ou sans agrandissement.
void present(IDXGISwapChain* chain);

// Taille de rendu si l'agrandissement est en cours ; faux sinon.
bool active(UINT& render_width, UINT& render_height, UINT& display_width, UINT& display_height);

// Libère les références. La carte graphique doit avoir fini.
void shutdown();

}  // namespace proxy
