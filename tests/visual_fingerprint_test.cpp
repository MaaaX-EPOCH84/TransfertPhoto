// L'empreinte visuelle, sur des scènes fabriquées : un dégradé, des taches
// floues et des rectangles de couleur, tirés d'une graine. Une même scène
// réduite, recompressée en WebP avec pertes ou éclaircie doit rester
// proche ; recadrée de quelques pour cent, modérément ; une autre scène,
// loin. Aucune vraie photo ici : les seuils des séries se vérifient en P56,
// puis sur de vraies rafales.
//
// Les bornes viennent de la mesure sur ces scènes (sanitizers, Linux) :
// même scène réduite, éclaircie ou recompressée, 0 à 6 bits ; recadrée de
// 3 %, 3 à 10 ; deux scènes différentes, 12 au moins sur 120 paires, 21 au
// moins sauf une. Un peu de marge, l'encodeur WebP n'ayant pas les mêmes
// calculs d'un processeur à l'autre.

#include "core/visual_fingerprint.hpp"

#include "core/rgb_image.hpp"
#include "core/webp_image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <webp/encode.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using transfertphoto::fingerprint_distance;
using transfertphoto::RgbImage;
using transfertphoto::visual_fingerprint;

namespace {

struct Blob {
    double x, y, radius;
    double r, g, b;
};

struct Box {
    double x0, y0, x1, y1;
    double r, g, b;
};

struct Scene {
    double top[3];
    double bottom[3];
    std::vector<Blob> blobs;
    std::vector<Box> boxes;
};

// Les tirages de std::mt19937 sont fixés par la norme, pas ceux des
// distributions : on ramène soi-même la sortie brute à [0, 1).
double unit(std::mt19937& random)
{
    return static_cast<double>(random()) / 4294967296.0;
}

Scene scene(std::uint32_t seed)
{
    std::mt19937 random(seed);
    Scene out{};
    for (auto& channel : out.top)
        channel = 255 * unit(random);
    for (auto& channel : out.bottom)
        channel = 255 * unit(random);
    for (int i = 0; i < 6; ++i)
        out.blobs.push_back({unit(random), unit(random), 0.05 + 0.2 * unit(random), 255 * unit(random),
                             255 * unit(random), 255 * unit(random)});
    for (int i = 0; i < 4; ++i) {
        const double x = unit(random) * 0.8;
        const double y = unit(random) * 0.8;
        out.boxes.push_back({x, y, x + 0.05 + 0.2 * unit(random), y + 0.05 + 0.2 * unit(random),
                             255 * unit(random), 255 * unit(random), 255 * unit(random)});
    }
    return out;
}

// La scène vue sur width × height pixels, décalée de (shift_x, shift_y) en
// fraction de sa largeur et de sa hauteur, éclaircie de brighten.
RgbImage render(const Scene& s, unsigned width, unsigned height, double shift_x = 0, double shift_y = 0,
                double brighten = 0)
{
    RgbImage image{width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 3)};
    auto* pixel = image.pixels.data();
    for (unsigned py = 0; py < height; ++py) {
        for (unsigned px = 0; px < width; ++px) {
            const double x = (px + 0.5) / width + shift_x;
            const double y = (py + 0.5) / height + shift_y;
            double colour[3];
            for (int c = 0; c < 3; ++c)
                colour[c] = s.top[c] + (s.bottom[c] - s.top[c]) * y;
            for (const auto& blob : s.blobs) {
                const double d2 = (x - blob.x) * (x - blob.x) + (y - blob.y) * (y - blob.y);
                const double weight = std::exp(-d2 / (blob.radius * blob.radius));
                const double target[3] = {blob.r, blob.g, blob.b};
                for (int c = 0; c < 3; ++c)
                    colour[c] += (target[c] - colour[c]) * weight;
            }
            for (const auto& box : s.boxes) {
                if (x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1) {
                    colour[0] = box.r;
                    colour[1] = box.g;
                    colour[2] = box.b;
                }
            }
            for (const double value : colour)
                *pixel++ = static_cast<std::uint8_t>(std::clamp(value + brighten, 0.0, 255.0));
        }
    }
    return image;
}

// L'image passée par un WebP avec pertes, à la qualité donnée.
RgbImage recompressed(const RgbImage& image, float quality)
{
    std::uint8_t* output = nullptr;
    const auto size = WebPEncodeRGB(image.pixels.data(), static_cast<int>(image.width),
                                    static_cast<int>(image.height), static_cast<int>(image.width * 3), quality,
                                    &output);
    REQUIRE(size > 0);
    std::vector<std::uint8_t> bytes(output, output + size);
    WebPFree(output);
    auto decoded = transfertphoto::decode_webp(bytes, 0);
    REQUIRE(decoded.width == image.width);
    return decoded;
}

std::uint64_t print_of(const RgbImage& image)
{
    const auto print = visual_fingerprint(image);
    REQUIRE(print.has_value());
    return *print;
}

unsigned distance(const RgbImage& a, const RgbImage& b)
{
    return fingerprint_distance(print_of(a), print_of(b));
}

} // namespace

TEST_CASE("fingerprint_distance compte les bits qui different", "[visual_fingerprint]")
{
    CHECK(fingerprint_distance(0, 0) == 0);
    CHECK(fingerprint_distance(0, ~std::uint64_t{0}) == 64);
    CHECK(fingerprint_distance(0b1011, 0b0110) == 3);
    CHECK(fingerprint_distance(std::uint64_t{1} << 63, 1) == 2);
}

TEST_CASE("visual_fingerprint ne rend rien pour une image vide", "[visual_fingerprint]")
{
    CHECK_FALSE(visual_fingerprint(RgbImage{}).has_value());
    // Des dimensions sans les pixels qui vont avec.
    CHECK_FALSE(visual_fingerprint(RgbImage{4, 4, std::vector<std::uint8_t>(10)}).has_value());
}

TEST_CASE("visual_fingerprint lit chaque ligne de gauche a droite", "[visual_fingerprint]")
{
    // Une image unie : aucun pixel plus sombre que son voisin.
    CHECK(print_of(RgbImage{18, 16, std::vector<std::uint8_t>(18 * 16 * 3, 128)}) == 0);

    // Un dégradé qui s'éclaircit vers la droite : tous les bits à 1 ; vers la
    // gauche : tous à 0, sauf l'égalité.
    RgbImage rising{90, 8, std::vector<std::uint8_t>(90 * 8 * 3)};
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 90; ++x)
            for (unsigned c = 0; c < 3; ++c)
                rising.pixels[(y * 90 + x) * 3 + c] = static_cast<std::uint8_t>(x * 2);
    CHECK(print_of(rising) == ~std::uint64_t{0});

    // Plus petite que la grille : chaque case prend au moins un pixel.
    RgbImage tiny{2, 1, {0, 0, 0, 255, 255, 255}};
    const auto print = visual_fingerprint(tiny);
    REQUIRE(print.has_value());
    CHECK(*print != 0);
}

TEST_CASE("visual_fingerprint ignore la taille et la luminosite", "[visual_fingerprint]")
{
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        CAPTURE(seed);
        const auto s = scene(seed);
        const auto large = render(s, 640, 480);
        CHECK(distance(large, render(s, 160, 120)) <= 4);
        CHECK(distance(large, transfertphoto::shrink_to_fit(large, 64)) <= 6);
        CHECK(distance(large, render(s, 640, 480, 0, 0, 25)) <= 4);
    }
}

TEST_CASE("visual_fingerprint resiste a la recompression", "[visual_fingerprint]")
{
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        CAPTURE(seed);
        const auto image = render(scene(seed), 640, 480);
        CHECK(distance(image, recompressed(image, 70)) <= 6);
        CHECK(distance(image, recompressed(image, 20)) <= 8);
    }
}

TEST_CASE("visual_fingerprint mesure un recadrage", "[visual_fingerprint]")
{
    unsigned shifted_total = 0;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        CAPTURE(seed);
        const auto s = scene(seed);
        const auto image = render(s, 640, 480);
        // Comme deux vues d'une rafale, l'appareil ayant un peu bougé.
        const auto moved = distance(image, render(s, 640, 480, 0.03, 0.02));
        CHECK(moved <= 12);
        shifted_total += moved;
        // Tourné d'un demi-tour : ce n'est plus la même vue.
        auto turned = image;
        std::reverse(turned.pixels.begin(), turned.pixels.end());
        CHECK(distance(image, turned) >= 20);
    }
    // Un recadrage se voit, en moyenne, plus qu'une recompression.
    CHECK(shifted_total >= 8);
}

TEST_CASE("visual_fingerprint separe des scenes differentes", "[visual_fingerprint]")
{
    std::vector<std::uint64_t> prints;
    for (std::uint32_t seed = 1; seed <= 16; ++seed)
        prints.push_back(print_of(render(scene(seed), 320, 240)));
    unsigned closest = 64;
    for (std::size_t i = 0; i < prints.size(); ++i)
        for (std::size_t j = i + 1; j < prints.size(); ++j)
            closest = std::min(closest, fingerprint_distance(prints[i], prints[j]));
    CAPTURE(closest);
    // Au-delà du cran « normal » (10) : il ne les confond pas.
    CHECK(closest > 10);
}
