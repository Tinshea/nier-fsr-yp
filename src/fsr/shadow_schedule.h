// Ombres lointaines à tour de rôle : quelle cascade sauter, et avec quelles matrices lire la texture des ombres
// (shadow_cache.h). Sans D3D12, pour être testé seul (tests/shadow_schedule_test.cpp).
//
// Bloc du jeu (cb10, 23 registres de 4 nombres), lu dans nos relevés : 0 = distances des cascades, 1 et 2 = réglages
// du filtre, 3 à 6 = vue de la lumière, 7 + 4c à 10 + 4c = matrice monde -> texture de la cascade c, en [-1, 1].
#pragma once

#include <cmath>
#include <cstddef>
#include <cstring>
#include <initializer_list>

namespace shadow_schedule {

constexpr std::size_t kFloats = 23 * 4;
constexpr unsigned kFirst = 2;  // cascades 2 et 3 : les deux tiers du coût des ombres (b4_s55)
constexpr unsigned kCascades = 4;
// Au-delà de ce déplacement en une image (3 % de la demi-largeur), l'ancienne ombre ne couvrirait plus bien les bords
// de l'image : la cascade est redessinée à chaque image.
constexpr float kMoved = 0.03f;

constexpr std::size_t matrix(unsigned cascade) { return (7 + 4 * cascade) * 4; }

// Ce bloc est bien celui des ombres : distances croissantes, cinq matrices dont la dernière ligne est 0 0 0 1.
inline bool is_block(const float (&b)[kFloats]) {
    for (const float value : b) {
        if (!std::isfinite(value)) return false;
    }
    if (!(b[0] > 0 && b[1] > b[0] && b[2] > b[1] && b[3] > b[2])) return false;
    for (unsigned row = 6; row <= 22; row += 4) {
        if (b[row * 4] != 0 || b[row * 4 + 1] != 0 || b[row * 4 + 2] != 0 || b[row * 4 + 3] != 1) return false;
    }
    return true;
}

class Schedule {
public:
    // Nouvelle image. `wanted` : option active.
    void next_frame(bool wanted) {
        for (unsigned c = kFirst; c < kCascades; ++c) {
            const unsigned bit = 1u << c;
            // Réutilisable seulement si elle vient d'être dessinée, avec des matrices connues.
            if (seen_ && (drawn_ & bit)) {
                std::memcpy(kept_[c], game_ + matrix(c), sizeof(kept_[c]));
                ready_ |= bit;
            } else {
                ready_ &= ~bit;
            }
        }
        turn_ = turn_ == kFirst ? kFirst + 1 : kFirst;
        const unsigned bit = 1u << turn_;
        skip_ = wanted && (ready_ & bit) && !(moving_ & bit) ? bit : 0;
        known_ = seen_;
        seen_ = false;
        drawn_ = 0;
    }

    // Cascades que le plugin saute dans l'image en cours (un bit chacune).
    unsigned skip() const { return skip_; }
    bool moving() const { return moving_ != 0; }

    void on_drawn(unsigned cascade) { drawn_ |= 1u << cascade; }

    // Bloc du jeu pour l'image en cours, branché après le dessin des ombres. Vrai si `out` doit le remplacer : la
    // cascade sautée y garde la matrice avec laquelle elle a été dessinée.
    bool on_block(const float (&game)[kFloats], float (&out)[kFloats]) {
        if (!seen_) {
            moving_ = 0;
            for (unsigned c = kFirst; c < kCascades; ++c) {
                if (known_ && moved(game_ + matrix(c), game + matrix(c))) moving_ |= 1u << c;
            }
            std::memcpy(game_, game, sizeof(game_));
            seen_ = true;
        }
        const unsigned reused = skip_ & ~drawn_;
        if (!reused) return false;
        std::memcpy(out, game, sizeof(out));
        for (unsigned c = kFirst; c < kCascades; ++c) {
            if (reused & (1u << c)) std::memcpy(out + matrix(c), kept_[c], sizeof(kept_[c]));
        }
        return true;
    }

private:
    static bool moved(const float* before, const float* after) {
        if (std::fabs(after[3] - before[3]) > kMoved || std::fabs(after[7] - before[7]) > kMoved) return true;
        // Taille ou direction : comparées à la longueur de la première ligne.
        const float size = std::sqrt(before[0] * before[0] + before[1] * before[1] + before[2] * before[2]);
        for (const int i : {0, 1, 2, 4, 5, 6}) {
            if (std::fabs(after[i] - before[i]) > kMoved * size) return true;
        }
        return false;
    }

    unsigned turn_ = kFirst;
    unsigned skip_ = 0, drawn_ = 0, ready_ = 0, moving_ = 0;
    bool seen_ = false;   // bloc vu dans l'image en cours
    bool known_ = false;  // et dans la précédente
    float game_[kFloats] = {};
    float kept_[kCascades][16] = {};
};

}  // namespace shadow_schedule
