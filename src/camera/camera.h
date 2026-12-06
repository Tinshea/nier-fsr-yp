// Caméra de la scène, lue dans les constantes du jeu.
// Matrices rangées par lignes, vecteur colonne : clip = projection * vue * monde.
#pragma once

#include <cstddef>

namespace camera {

// Début du bloc de constantes de la caméra : vue, projection, puis leur produit.
struct Block {
    float view[16];
    float projection[16];
    float view_projection[16];
};

// Vrai si `data` commence bien par un tel bloc (vérifié par le calcul, pas par l'emplacement seul).
bool parse(const void* data, std::size_t size, Block& out);

// Matrice qui amène une position (clip) de l'image courante vers l'image précédente.
bool reprojection(const Block& current, const Block& previous, float out[16]);

// Caméra vue pendant l'image en cours d'enregistrement.
void submit(const Block& block);

// À appeler à chaque présentation.
void end_frame();

// Faux tant qu'on n'a pas la caméra de deux images successives.
bool frame_reprojection(float out[16]);

// Ce que FSR doit savoir de la caméra pour l'image en cours d'enregistrement.
struct Motion {
    float reprojection[16];  // clip de l'image en cours -> clip de l'image précédente
    float near_plane;
    float far_plane;
    float fov_y;      // radians
    float position[3];  // dans le monde
    float right[3];     // axes de la caméra, dans le monde
    float up[3];
    float forward[3];
    bool continuous;  // faux : image précédente inconnue ou changement de plan, `reprojection` à ignorer
};

// Faux tant que la caméra de l'image en cours n'a pas été vue.
bool recording_motion(Motion& out);

}  // namespace camera
