#pragma once

#include <cstdint>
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

// L'image tournée ou retournée selon une orientation EXIF (1 à 8) : celle
// qu'on voit une fois l'orientation appliquée. Une orientation inconnue la
// laisse telle quelle.
[[nodiscard]] RgbImage apply_orientation(const RgbImage& image, unsigned orientation);

// L'image réduite pour que son grand côté tienne dans max_side (0 : telle
// quelle), par moyenne des pixels que couvre chaque pixel d'arrivée ; jamais
// agrandie.
[[nodiscard]] RgbImage shrink_to_fit(RgbImage image, unsigned max_side);

} // namespace transfertphoto
