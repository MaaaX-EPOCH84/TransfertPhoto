#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace transfertphoto {

// Une image décodée, trois octets par pixel (rouge, vert, bleu), ligne après
// ligne, sans transparence.
struct RgbImage {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<std::uint8_t> pixels; // vide si rien ne s'est décodé

    [[nodiscard]] bool empty() const noexcept { return pixels.empty(); }
};

// Une photo WebP décodée, la transparence posée sur du blanc, réduite pour
// que son grand côté tienne dans max_side (0 : taille réelle), jamais
// agrandie. Une image fixe est réduite par le décodeur lui-même ; d'un WebP
// animé, la première image, composée sur toute la toile. Une image vide si
// rien ne se décode ; ne lève jamais.
[[nodiscard]] RgbImage decode_webp(std::span<const std::uint8_t> bytes, unsigned max_side) noexcept;

} // namespace transfertphoto
