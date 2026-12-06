// Retouche de pixel shaders DXBC (SM 5.0) : les lectures faites avec les coordonnées d'entrée v1 (TEXCOORD0)
// utilisent à la place ces coordonnées multipliées par une échelle. Les instructions dont le numéro est dans
// `keep` gardent les coordonnées d'origine (calcul de position).
#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

namespace capture::shader_patch {

// FNV-1a du code, comme dans l'inventaire (nom des fichiers nier_fsr_shaders\<empreinte>.cso).
uint64_t fingerprint(const void* code, size_t size);

// Empreinte DXBC (octets 4 à 19) d'un conteneur complet.
void container_checksum(const uint8_t* data, size_t size, uint8_t out[16]);

// Renvoie false si le shader n'a pas la forme attendue (rien n'est alors modifié).
bool scale_input_uv(const void* code, size_t size, float scale, const std::set<unsigned>& keep,
                    std::vector<uint8_t>& out, unsigned* changed = nullptr);

}  // namespace capture::shader_patch
