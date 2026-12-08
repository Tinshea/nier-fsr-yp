// Enveloppe de swap chain (génération d'images) : le jeu reçoit des tampons intermédiaires, copiés dans les vrais
// tampons juste avant l'affichage. L'agrandissement par l'échelle de rendu de NAMS n'existe plus (P2 : le mode FSR
// réduit la zone dessinée dans des cibles pleine taille, voir fsr/region.h).
#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

namespace proxy {

// Remplace la vraie swap chain `*chain` par l'enveloppe. Faux : `*chain` est inchangée.
bool wrap(IDXGISwapChain1** chain, ID3D12CommandQueue* queue);

// Génération d'images : le plein écran exclusif demandé par le jeu devient un plein écran sans bordure. En
// exclusif, DXGI modifie la fenêtre depuis le thread d'affichage de FidelityFX et le jeu se fige quand on le
// réduit. À régler avant wrap().
void set_borderless(bool borderless);

// Appelé après chaque ResizeBuffers du jeu sur la swap chain suivie.
// Appelés quand le jeu libère la swap chain enveloppée : `before` avant de libérer la vraie, `after` ensuite.
void set_release_callbacks(void (*before)(), void (*after)());
void set_resized_callback(void (*callback)(IDXGISwapChain*));

// Libère les références. La carte graphique doit avoir fini.
void shutdown();

}  // namespace proxy
