#include "core/webp_image.hpp"

#include "core/preview.hpp"
#include "exif_samples.hpp"
#include "memory_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <webp/encode.h>
#include <webp/mux.h>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::decode_webp;
using transfertphoto::RgbImage;

namespace {

using Rgba = std::array<std::uint8_t, 4>;

constexpr Rgba red{255, 0, 0, 255};
constexpr Rgba green{0, 255, 0, 255};
constexpr Rgba blue{0, 0, 255, 255};

// Une image d'une seule couleur, ou d'une couleur par moitié gauche et droite.
std::vector<std::uint8_t> pixels(unsigned width, unsigned height, Rgba left, Rgba right)
{
    std::vector<std::uint8_t> out;
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const auto& color = x < width / 2 ? left : right;
            out.insert(out.end(), color.begin(), color.end());
        }
    return out;
}

std::vector<std::uint8_t> encoded(const std::vector<std::uint8_t>& rgba, unsigned width, unsigned height,
                                  bool lossless)
{
    std::uint8_t* output = nullptr;
    const auto w = static_cast<int>(width);
    const auto h = static_cast<int>(height);
    const auto size = lossless ? WebPEncodeLosslessRGBA(rgba.data(), w, h, w * 4, &output)
                               : WebPEncodeRGBA(rgba.data(), w, h, w * 4, 90.0f, &output);
    REQUIRE(size > 0);
    std::vector<std::uint8_t> bytes(output, output + size);
    WebPFree(output);
    return bytes;
}

std::vector<std::uint8_t> still(unsigned width, unsigned height, Rgba color, bool lossless = false)
{
    return encoded(pixels(width, height, color, color), width, height, lossless);
}

std::vector<std::uint8_t> assembled(WebPMux* mux)
{
    WebPData data;
    WebPDataInit(&data);
    REQUIRE(WebPMuxAssemble(mux, &data) == WEBP_MUX_OK);
    std::vector<std::uint8_t> bytes(data.bytes, data.bytes + data.size);
    WebPDataClear(&data);
    WebPMuxDelete(mux);
    return bytes;
}

struct Frame {
    std::vector<std::uint8_t> bitstream;
    int x = 0; // décalages pairs, le format les range divisés par deux
    int y = 0;
};

// Une animation assemblée image par image, chacune à sa place sur la toile.
std::vector<std::uint8_t> animation(int canvas_width, int canvas_height, const std::vector<Frame>& frames)
{
    WebPMux* mux = WebPMuxNew();
    REQUIRE(mux != nullptr);
    for (const auto& frame : frames) {
        WebPMuxFrameInfo info{};
        info.bitstream = {frame.bitstream.data(), frame.bitstream.size()};
        info.x_offset = frame.x;
        info.y_offset = frame.y;
        info.duration = 100;
        info.id = WEBP_CHUNK_ANMF;
        info.dispose_method = WEBP_MUX_DISPOSE_NONE;
        info.blend_method = WEBP_MUX_BLEND;
        REQUIRE(WebPMuxPushFrame(mux, &info, 1) == WEBP_MUX_OK);
    }
    // Fond opaque noir annoncé : la première image ne doit pas s'y poser.
    const WebPMuxAnimParams params{0xFF000000u, 0};
    REQUIRE(WebPMuxSetAnimationParams(mux, &params) == WEBP_MUX_OK);
    REQUIRE(WebPMuxSetCanvasSize(mux, canvas_width, canvas_height) == WEBP_MUX_OK);
    return assembled(mux);
}

std::array<int, 3> at(const RgbImage& image, unsigned x, unsigned y)
{
    const auto* pixel = image.pixels.data() + (std::size_t{y} * image.width + x) * 3;
    return {pixel[0], pixel[1], pixel[2]};
}

bool near(const std::array<int, 3>& actual, std::array<int, 3> expected, int tolerance = 8)
{
    for (std::size_t channel = 0; channel < 3; ++channel)
        if (std::abs(actual[channel] - expected[channel]) > tolerance)
            return false;
    return true;
}

} // namespace

TEST_CASE("un WebP se decode reduit a la taille demandee, dans ses proportions")
{
    const auto landscape = decode_webp(still(400, 200, red), 160);
    REQUIRE_FALSE(landscape.empty());
    CHECK(landscape.width == 160);
    CHECK(landscape.height == 80);
    CHECK(landscape.pixels.size() == 160u * 80u * 3u);
    CHECK(near(at(landscape, 80, 40), {255, 0, 0}));

    const auto portrait = decode_webp(still(100, 300, blue), 150);
    CHECK(portrait.width == 50);
    CHECK(portrait.height == 150);
    CHECK(near(at(portrait, 25, 75), {0, 0, 255}));
}

TEST_CASE("un WebP plus petit que demande n'est pas agrandi")
{
    const auto bytes = still(50, 30, green, true);
    for (const unsigned max_side : {0u, 50u, 160u}) {
        INFO(max_side);
        const auto image = decode_webp(bytes, max_side);
        CHECK(image.width == 50);
        CHECK(image.height == 30);
        CHECK(at(image, 10, 10) == std::array{0, 255, 0});
    }
}

TEST_CASE("la transparence d'un WebP se pose sur du blanc")
{
    // Moitié gauche transparente sur du bleu caché, moitié droite à demi
    // opaque sur du noir.
    const auto bytes = encoded(pixels(8, 4, {0, 0, 255, 0}, {0, 0, 0, 128}), 8, 4, true);
    const auto image = decode_webp(bytes, 0);
    REQUIRE(image.width == 8);
    CHECK(at(image, 1, 1) == std::array{255, 255, 255});
    CHECK(near(at(image, 6, 1), {127, 127, 127}, 1));
}

TEST_CASE("d'un WebP anime, la premiere image seule, reduite comme une fixe")
{
    const auto bytes = animation(40, 20, {{still(40, 20, red, true)}, {still(40, 20, blue, true)}});
    const auto whole = decode_webp(bytes, 0);
    REQUIRE(whole.width == 40);
    REQUIRE(whole.height == 20);
    CHECK(at(whole, 0, 0) == std::array{255, 0, 0});
    CHECK(at(whole, 39, 19) == std::array{255, 0, 0});

    const auto small = decode_webp(bytes, 10);
    REQUIRE(small.width == 10);
    REQUIRE(small.height == 5);
    CHECK(at(small, 5, 2) == std::array{255, 0, 0});
}

TEST_CASE("la premiere image d'un WebP anime se place sur la toile, le reste en blanc")
{
    const auto bytes = animation(40, 20, {{still(20, 10, red, true), 10, 6}});
    const auto whole = decode_webp(bytes, 0);
    REQUIRE(whole.width == 40);
    REQUIRE(whole.height == 20);
    CHECK(at(whole, 0, 0) == std::array{255, 255, 255});
    CHECK(at(whole, 9, 6) == std::array{255, 255, 255});
    CHECK(at(whole, 10, 6) == std::array{255, 0, 0});
    CHECK(at(whole, 29, 15) == std::array{255, 0, 0});
    CHECK(at(whole, 30, 16) == std::array{255, 255, 255});

    // Réduit de moitié : chaque pixel d'arrivée couvre quatre pixels de la toile.
    const auto half = decode_webp(bytes, 20);
    REQUIRE(half.width == 20);
    REQUIRE(half.height == 10);
    CHECK(at(half, 0, 0) == std::array{255, 255, 255});
    CHECK(at(half, 7, 5) == std::array{255, 0, 0});
}

TEST_CASE("un WebP abime ou tronque ne rend rien et ne fait rien tomber")
{
    CHECK(decode_webp({}, 160).empty());
    const std::string text = "pas une photo";
    const std::vector<std::uint8_t> garbage(text.begin(), text.end());
    CHECK(decode_webp(garbage, 160).empty());

    for (const auto& bytes : {still(64, 64, red), animation(40, 20, {{still(40, 20, red, true)}})}) {
        for (std::size_t size = 0; size < bytes.size(); size += 7) {
            const std::vector<std::uint8_t> truncated(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size));
            const auto image = decode_webp(truncated, 32);
            CHECK(image.pixels.size() == std::size_t{image.width} * image.height * 3);
        }
        auto damaged = bytes;
        for (std::size_t index = 30; index < damaged.size(); index += 5)
            damaged[index] ^= 0x5A;
        const auto image = decode_webp(damaged, 32);
        CHECK(image.pixels.size() == std::size_t{image.width} * image.height * 3);
    }
}

TEST_CASE("un WebP encode rend l'orientation de son bloc EXIF")
{
    for (const unsigned orientation : {1u, 3u, 6u, 8u}) {
        INFO(orientation);
        const auto bitstream = still(64, 32, green);
        WebPMux* mux = WebPMuxNew();
        REQUIRE(mux != nullptr);
        const WebPData image{bitstream.data(), bitstream.size()};
        REQUIRE(WebPMuxSetImage(mux, &image, 1) == WEBP_MUX_OK);
        const auto tiff = tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), orientation);
        const WebPData exif{tiff.data(), tiff.size()};
        REQUIRE(WebPMuxSetChunk(mux, "EXIF", &exif, 1) == WEBP_MUX_OK);
        const auto bytes = assembled(mux);

        MemorySource source;
        source.contents["photo.webp"] = bytes;
        CHECK(transfertphoto::read_embedded_preview(source, "photo.webp", bytes.size()).orientation == orientation);
        const auto decoded = decode_webp(bytes, 0);
        CHECK(decoded.width == 64);
        CHECK(decoded.height == 32);
    }
}
