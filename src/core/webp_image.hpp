#pragma once

#include "core/rgb_image.hpp"

#include <cstdint>
#include <span>

namespace transfertphoto {

// Une photo WebP décodée, la transparence posée sur du blanc, réduite pour
// que son grand côté tienne dans max_side (0 : taille réelle), jamais
// agrandie. Une image fixe est réduite par le décodeur lui-même ; d'un WebP
// animé, la première image, composée sur toute la toile. Une image vide si
// rien ne se décode ; ne lève jamais.
[[nodiscard]] RgbImage decode_webp(std::span<const std::uint8_t> bytes, unsigned max_side) noexcept;

} // namespace transfertphoto
