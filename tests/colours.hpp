#pragma once

// Lire la couleur d'un pixel d'une image décodée, avec la marge qu'il faut à
// une image compressée, pour les échantillons faits de couleurs unies.

#include "core/rgb_image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace test_support {

enum class Colour { red, green, blue, yellow, magenta, cyan, white, black, other };

inline Colour colour_at(const transfertphoto::RgbImage& image, unsigned x, unsigned y)
{
    REQUIRE(x < image.width);
    REQUIRE(y < image.height);
    const auto* p = image.pixels.data() + (std::size_t{y} * image.width + x) * 3;
    const auto level = [](std::uint8_t value) { return value > 200 ? 1 : value < 60 ? 0 : -1; };
    const int r = level(p[0]);
    const int g = level(p[1]);
    const int b = level(p[2]);
    if (r < 0 || g < 0 || b < 0)
        return Colour::other;
    static constexpr Colour by_bits[8] = {Colour::black, Colour::blue,    Colour::green,  Colour::cyan,
                                          Colour::red,   Colour::magenta, Colour::yellow, Colour::white};
    return by_bits[r * 4 + g * 2 + b];
}

inline Colour centre(const transfertphoto::RgbImage& image)
{
    return colour_at(image, image.width / 2, image.height / 2);
}

// Les quatre coins, un peu en retrait : haut gauche, haut droit, bas
// gauche, bas droit.
inline std::vector<Colour> corners(const transfertphoto::RgbImage& image)
{
    const unsigned right = image.width - 5;
    const unsigned bottom = image.height - 5;
    return {colour_at(image, 4, 4), colour_at(image, right, 4), colour_at(image, 4, bottom),
            colour_at(image, right, bottom)};
}

// Un échantillon versionné de tests/data.
inline std::vector<std::uint8_t> data_sample(const std::string& name)
{
    const auto path = std::filesystem::path(TEST_DATA_DIR) / name;
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace test_support
