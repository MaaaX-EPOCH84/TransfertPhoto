#pragma once

#include "core/rgb_image.hpp"

#include <cstdint>
#include <optional>

namespace transfertphoto {

// L'empreinte visuelle d'une photo, pour reconnaître les photos qui se
// ressemblent : un dHash de 64 bits. L'image est ramenée en gris sur 9 × 8
// pixels, chacun la moyenne de ceux qu'il couvre ; chaque bit dit si un
// pixel est plus sombre que son voisin de droite, ligne après ligne. Elle ne
// dépend ni de la taille de l'image, ni de sa luminosité d'ensemble, ni
// guère de sa compression ; elle change avec le cadrage et le contenu.
//
// Rien pour une image vide.
[[nodiscard]] std::optional<std::uint64_t> visual_fingerprint(const RgbImage& image) noexcept;

// Le nombre de bits qui diffèrent entre deux empreintes, de 0 (identiques)
// à 64.
[[nodiscard]] unsigned fingerprint_distance(std::uint64_t a, std::uint64_t b) noexcept;

} // namespace transfertphoto
