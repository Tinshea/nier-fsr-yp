// Copie du contenu de textures du jeu vers le disque (nier_fsr_dump_N_<rôle>.raw).
// La copie est ajoutée à la command list du jeu juste après que la texture cesse d'être une cible.
#pragma once

#include <d3d12.h>

namespace capture::dump {

enum class Role { None, Scene, LinearDepth, Depth, Velocity, Count };

const char* role_name(Role role);

struct Calls {
    void(STDMETHODCALLTYPE* barrier)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
    void(STDMETHODCALLTYPE* copy)(ID3D12GraphicsCommandList*, const D3D12_TEXTURE_COPY_LOCATION*, UINT, UINT, UINT,
                                  const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*);
};

// Démarre une nouvelle série de copies.
void begin(ID3D12Device* device);

// `state` est l'état courant de la texture ; il est rétabli après la copie.
void copy_texture(ID3D12GraphicsCommandList* list, const Calls& calls, Role role, ID3D12Resource* resource,
                  D3D12_RESOURCE_STATES state);

// Écrit les fichiers. À appeler quand la carte graphique a fini les images capturées.
void write(int capture_index);

}  // namespace capture::dump
