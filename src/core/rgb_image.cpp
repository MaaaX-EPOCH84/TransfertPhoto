#include "core/rgb_image.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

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

RgbImage shrink_to_fit(RgbImage image, unsigned max_side)
{
    const unsigned w = image.width;
    const unsigned h = image.height;
    if (image.empty() || max_side == 0 || std::max(w, h) <= max_side)
        return image;
    const auto scaled = [max_side](unsigned side, unsigned longest) {
        return static_cast<unsigned>(
            std::max<std::uint64_t>(1, (std::uint64_t{side} * max_side + longest / 2) / longest));
    };
    const unsigned longest = std::max(w, h);
    RgbImage out{scaled(w, longest), scaled(h, longest), {}};
    out.pixels.resize(std::size_t{out.width} * out.height * 3);
    auto* target = out.pixels.data();
    for (unsigned ty = 0; ty < out.height; ++ty) {
        const auto y0 = static_cast<unsigned>(std::uint64_t{ty} * h / out.height);
        const auto y1 = std::max(y0 + 1, static_cast<unsigned>(std::uint64_t{ty + 1} * h / out.height));
        for (unsigned tx = 0; tx < out.width; ++tx) {
            const auto x0 = static_cast<unsigned>(std::uint64_t{tx} * w / out.width);
            const auto x1 = std::max(x0 + 1, static_cast<unsigned>(std::uint64_t{tx + 1} * w / out.width));
            std::uint64_t sums[3] = {};
            for (unsigned y = y0; y < y1; ++y) {
                const auto* pixel = image.pixels.data() + (std::size_t{y} * w + x0) * 3;
                for (unsigned x = x0; x < x1; ++x, pixel += 3)
                    for (std::size_t channel = 0; channel < 3; ++channel)
                        sums[channel] += pixel[channel];
            }
            const std::uint64_t count = std::uint64_t{y1 - y0} * (x1 - x0);
            for (const auto sum : sums)
                *target++ = static_cast<std::uint8_t>((sum + count / 2) / count);
        }
    }
    return out;
}

} // namespace transfertphoto
