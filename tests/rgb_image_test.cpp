#include "core/rgb_image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

// Noms de tests sans accents : voir version_test.cpp.

using transfertphoto::apply_orientation;
using transfertphoto::RgbImage;

namespace {

// Une image de 3 × 2 dont chaque pixel porte sa lettre dans ses trois
// octets :
//   a b c
//   d e f
RgbImage letters()
{
    RgbImage image{3, 2, {}};
    for (const char letter : {'a', 'b', 'c', 'd', 'e', 'f'})
        image.pixels.insert(image.pixels.end(), 3, static_cast<std::uint8_t>(letter));
    return image;
}

// Les lettres de l'image, ligne après ligne.
std::string read(const RgbImage& image)
{
    std::string out;
    for (std::size_t i = 0; i < image.pixels.size(); i += 3)
        out += static_cast<char>(image.pixels[i]);
    return out;
}

} // namespace

TEST_CASE("apply_orientation suit les huit orientations EXIF", "[rgb_image]")
{
    const auto image = letters();
    struct Expected {
        unsigned orientation;
        unsigned width;
        unsigned height;
        const char* pixels;
    };
    for (const auto& expected : {
             Expected{1, 3, 2, "abcdef"},
             Expected{2, 3, 2, "cbafed"},
             Expected{3, 3, 2, "fedcba"},
             Expected{4, 3, 2, "defabc"},
             Expected{5, 2, 3, "adbecf"},
             Expected{6, 2, 3, "daebfc"},
             Expected{7, 2, 3, "fcebda"},
             Expected{8, 2, 3, "cfbead"},
             Expected{0, 3, 2, "abcdef"},
             Expected{9, 3, 2, "abcdef"},
         }) {
        INFO("orientation " << expected.orientation);
        const auto turned = apply_orientation(image, expected.orientation);
        CHECK(turned.width == expected.width);
        CHECK(turned.height == expected.height);
        CHECK(read(turned) == expected.pixels);
    }
    CHECK(apply_orientation(RgbImage{}, 6).empty());
}
