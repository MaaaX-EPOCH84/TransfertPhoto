#pragma once

#include "core/source.hpp"

#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>
#include <vector>

namespace transfertphoto {

// Ce qu'il faut pour montrer une photo en vignette sans la décoder en entier.
struct PhotoPreview {
    std::vector<std::uint8_t> jpeg; // la vignette intégrée, vide s'il n'y en a pas
    unsigned width = 0;             // ses dimensions, 0 si inconnues
    unsigned height = 0;
    // L'orientation EXIF de la photo, 1 à 8, 1 si absente : la vignette
    // intégrée est rangée comme le capteur, il faut la tourner pour la montrer.
    unsigned orientation = 1;
    std::error_code source_error;
};

// Pour demander le plus grand aperçu intégré, celui de la vue en grand.
inline constexpr unsigned largest_preview = std::numeric_limits<unsigned>::max();

// La plus petite vignette JPEG intégrée dont le grand côté atteint
// min_side, à défaut la plus grande ; et l'orientation de la photo. Lit par
// Exiv2 au travers de la source ; ne lève jamais. Vaut pour les RAW : leurs
// aperçus sont rangés comme le capteur, l'orientation s'y applique aussi.
[[nodiscard]] PhotoPreview read_embedded_preview(Source& source, std::string_view relative_path, std::uint64_t size,
                                                 unsigned min_side = 120);

} // namespace transfertphoto
