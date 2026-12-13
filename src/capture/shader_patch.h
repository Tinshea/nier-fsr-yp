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
// `fit_screen` : pour un shader qui rebâtit une position 3D depuis ses coordonnées, les constantes « ×2 » de la
// conversion coordonnées -> -1..1 sont divisées par `scale`, et les tests de bord « <= 1 » comparent à `scale`.
bool scale_input_uv(const void* code, size_t size, float scale, const std::set<unsigned>& keep,
                    std::vector<uint8_t>& out, unsigned* changed = nullptr, bool fit_screen = false);

// P2 : pixel shader qui lit une texture d'écran au texel « taille de la texture x position » : la taille rendue par
// `resinfo` est multipliée par `scale`, pour que la lecture reste dans la zone réduite. Faux si le shader n'a pas
// exactement un `resinfo` vers deux composantes d'un registre temporaire.
bool scale_size_query(const void* code, size_t size, float scale, std::vector<uint8_t>& out);

// P2 : pixel shader dont l'instruction `instruction` (numérotée après les déclarations) est la multiplication d'une
// position d'écran, venue du vertex shader, par la taille inverse de la texture : son résultat est multiplié par
// `scale`, pour que la lecture reste dans la zone réduite. Faux si cette instruction n'est pas un `mul` vers un
// registre temporaire.
bool scale_mul_result(const void* code, size_t size, unsigned instruction, float scale, std::vector<uint8_t>& out);

// P4 : vertex shader de la vitesse des objets (`a4f4147be50789ee`) : le déplacement n'est plus ramené à zéro quand
// il est négatif ou sous le seuil du jeu, et l'étirement des sommets le long du mouvement est supprimé. Faux si le
// shader n'a pas la forme attendue (rien n'est alors modifié).
bool signed_object_velocity(const void* code, size_t size, std::vector<uint8_t>& out);

// P4 : pixel shader de la vitesse des objets (`f69e587412ba4850`) : remplacé par une version qui marque ses pixels
// (voir fsr/motion_shader.h). `code` n'est pas lu : à n'appeler que pour ce shader.
bool marked_object_velocity(const void* code, size_t size, std::vector<uint8_t>& out);

// P4 : pixel shader de la vitesse de la caméra (`4f81d3c6a6ea2fae`) : écrit le neutre partout, pour que la cible de
// vitesse ne contienne que celle des objets.
bool neutral_camera_velocity(const void* code, size_t size, std::vector<uint8_t>& out);

// P4 : pixel shader qui applique le flou de mouvement (`4b724da853e48ecf`) : le décalage devient nul, la scène
// ressort telle quelle.
bool disable_motion_blur(const void* code, size_t size, std::vector<uint8_t>& out);

// Pixel shader des surfaces transparentes (`174bec2e559b1339`) : il compare sa profondeur, vue de la lumière, à la
// copie des ombres, plus petite que la profondeur de `bias`. Quand il lit la profondeur à la place, `bias` est ajouté à
// la sienne : la comparaison rend la même réponse. Faux si le shader n'a pas la forme attendue.
bool bias_shadow_compare(const void* code, size_t size, float bias, std::vector<uint8_t>& out);

// Vertex shader du masque d'ombres refait : mêmes sorties, mais le TEXCOORD0 lu pour la profondeur est divisé par
// `ratio` ; le rayon de vue (TEXCOORD1) ne l'est pas. Le jeu en a deux formes selon le lieu, `c23e3f4c4e25a4da` (DXIL)
// et `7e916fd68d5fe90b` (SM 5) : `dxil` choisit le format. Faux si ce ratio n'est pas précompilé.
bool compile_shadow_mask_vertex(float ratio, bool dxil, std::vector<uint8_t>& out);

}  // namespace capture::shader_patch
