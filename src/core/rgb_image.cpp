#include "core/rgb_image.hpp"

#include <cstddef>

namespace transfertphoto {

RgbImage apply_orientation(const RgbImage& image, unsigned orientation)
{
    if (orientation < 2 || orientation > 8 || image.empty())
        return image;
    const unsigned w = image.width;
    const unsigned h = image.height;
    // De 5 à 8, l'image passe par une diagonale : largeur et hauteur s'échangent.
    const bool transposed = orientation >= 5;
    RgbImage out{transposed ? h : w, transposed ? w : h, {}};
    out.pixels.resize(image.pixels.size());
    auto* target = out.pixels.data();
    for (unsigned y = 0; y < out.height; ++y) {
        for (unsigned x = 0; x < out.width; ++x) {
            // Le pixel d'origine de chaque pixel d'arrivée.
            unsigned sx = x;
            unsigned sy = y;
            switch (orientation) {
            case 2: // miroir horizontal
                sx = w - 1 - x;
                break;
            case 3: // demi-tour
                sx = w - 1 - x;
                sy = h - 1 - y;
                break;
            case 4: // miroir vertical
                sy = h - 1 - y;
                break;
            case 5: // transposée
                sx = y;
                sy = x;
                break;
            case 6: // quart de tour à droite
                sx = y;
                sy = h - 1 - x;
                break;
            case 7: // transposée par l'autre diagonale
                sx = w - 1 - y;
                sy = h - 1 - x;
                break;
            case 8: // quart de tour à gauche
                sx = w - 1 - y;
                sy = x;
                break;
            default:
                break;
            }
            const auto* source = image.pixels.data() + (std::size_t{sy} * w + sx) * 3;
            *target++ = source[0];
            *target++ = source[1];
            *target++ = source[2];
        }
    }
    return out;
}

} // namespace transfertphoto
