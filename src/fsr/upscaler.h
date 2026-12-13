// FSR 3.1 ou 4. En Native AA, enregistré dans la command list du jeu : prépare la profondeur et les vecteurs
// de mouvement, lance FSR sur la scène, puis recopie le résultat dans la texture de scène.
//
// Remplace le tas de descripteurs, le pipeline et la signature racine de calcul : à l'appelant de les
// rebrancher (list_state::restore), et de poser un list_state::Ours autour de l'appel.
#pragma once

#include <d3d12.h>

#include <string>

#include "camera/camera.h"

namespace fsr {

struct Inputs {
    ID3D12GraphicsCommandList* list;
    ID3D12Resource* color;  // scène R11G11B10F, avant bloom ; reçoit le résultat
    D3D12_RESOURCE_STATES color_state;
    ID3D12Resource* depth;  // D24S8 de la scène, non inversée
    D3D12_RESOURCE_STATES depth_state;
    float jitter_x;  // en pixels, vers la droite et vers le bas
    float jitter_y;
    camera::Motion camera;
    float frame_ms;
    bool reset;  // oublier les images précédentes
    UINT render_width = 0;  // zone de rendu dans la scène (P2) ; 0 : toute la scène
    UINT render_height = 0;
    // P4 : cible de vitesse des objets du jeu (RGBA8, neutre à 128) et son état ; nul : pas de vitesse d'objets.
    ID3D12Resource* velocity = nullptr;
    D3D12_RESOURCE_STATES velocity_state = D3D12_RESOURCE_STATE_COMMON;
    // prepare_only() seulement : profondeur et mouvements donnés `coarse` fois plus petits par côté (1 : en entier). Un
    // point lu sur ceux de la scène, sans moyenne ; mouvements en pixels de la taille réduite.
    float coarse = 1;
};

// Profondeur et vecteurs de mouvement préparés pour l'image en cours, en lecture pour un shader de calcul.
struct Prepared {
    ID3D12GraphicsCommandList* list;
    ID3D12Resource* depth;   // R32F
    ID3D12Resource* motion;  // RG16F, en pixels
    UINT width;
    UINT height;
    float jitter_x;
    float jitter_y;
    camera::Motion camera;
    float frame_ms;
    bool reset;
};

// Appelé par dispatch() et prepare_only() après cette préparation, dans la même command list. Nul : personne.
void set_prepared_callback(void (*callback)(const Prepared&));

// Chemin complet de amd_fidelityfx_dx12.dll.
void set_library(const std::wstring& path);

// Version majeure voulue : 3 (FSR 3.1) ou 4 (FSR 4, apporté par le pilote AMD). Prise en compte au
// lancement suivant. Absente : la version par défaut de la bibliothèque est utilisée.
void set_version(int major);

// Durées moyennes sur la carte graphique depuis le dernier appel, en millisecondes.
struct Cost {
    double prepare = 0;  // profondeur et mouvements
    double fsr = 0;
    double copy = 0;  // recopie dans la scène
    unsigned samples = 0;
    double total() const { return prepare + fsr + copy; }
};
Cost take_cost();
// Totaux depuis le lancement, jamais remis à zéro (benchmark : différence entre deux lectures).
struct Totals {
    double ms = 0;  // préparation + FSR + recopie
    unsigned long long samples = 0;
};
Totals totals();

// Faux : rien n'a été enregistré (bibliothèque absente, échec de création) ; la scène est intacte.
bool dispatch(const Inputs& inputs);
// Génération d'images sans FSR : prépare seulement la profondeur et les mouvements, et les donne à la fonction de
// set_prepared_callback(). La scène n'est pas touchée et aucun contexte FSR n'est créé. Mêmes règles que dispatch().
bool prepare_only(const Inputs& inputs);

// P3 : au début des effets transparents, copie la zone de rendu (width x height) de `color`, alors en
// RENDER_TARGET, dans une texture du plugin. dispatch() génère ensuite le masque réactif d'après cette copie et
// la scène complète. Faux : pas de copie (échec, ou masque refusé par cette version de FSR).
bool capture_opaque(ID3D12GraphicsCommandList* list, ID3D12Resource* color, UINT width, UINT height);
// Oublie la copie (nouvelle image).
void discard_opaque();
// Vrai une fois après chaque lancement qui a généré un masque : donne le masque (au repos en UAV) et la copie de
// la scène (au repos en COPY_DEST), pour les copier vers le disque pendant un relevé.
bool take_reactive_textures(ID3D12Resource*& mask, ID3D12Resource*& opaque);
// Vrai une fois après chaque lancement : la scène où FSR vient de recopier son image, la command list qui a fait la
// recopie et l'état de la scène, pour copier l'image agrandie vers le disque pendant un relevé.
bool take_upscaled(const void* list, ID3D12Resource*& color, D3D12_RESOURCE_STATES& state);
// Masques réactifs générés depuis le dernier appel.
unsigned take_reactive_count();

// Renforcement des détails après FSR : 0 (aucun) à 1.
void set_sharpness(float sharpness);

// Fréquence des horodatages de la file du jeu, pour journaliser le coût. Zéro : pas de mesure.
void set_timestamp_frequency(UINT64 ticks_per_second);

// Vrai après un échec définitif : FSR ne sera plus lancé.
bool failed();

// Ratio d'agrandissement d'un mode de qualité (0 Native AA ... 4 Ultra Performance) d'après FidelityFX ; faux si
// la bibliothèque n'est pas chargée.
bool quality_ratio(int mode, float& ratio);

// Libère tout. La carte graphique doit avoir fini.
void shutdown();

}  // namespace fsr
