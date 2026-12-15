// Les photos HEIF, décodées par libheif et son greffon FFmpeg.
//
// Les échantillons tests/data/heif_* sont faits par tests/data/make_heif.py
// (HEVC de ffmpeg 6.1 et libx265, boîtes HEIF écrites à la main) : quatre
// quarts unis, rouge, vert, bleu et blanc dans l'image principale, cyan,
// magenta, jaune et noir dans la vignette. Les coins attendus sont ceux que
// rend la libheif 1.17 du système de développement, par ImageMagick : pour
// imir, c'est sa lecture qui fait foi ici, et la nôtre doit s'y accorder.
// Aucun fichier d'iPhone ni de boîtier Canon : ces échantillons en imitent
// la structure, pas le contenu.

#include "core/heif_image.hpp"

#include "colours.hpp"
#include "failing_source.hpp"
#include "memory_source.hpp"
#include "test_files.hpp"

#include "core/directory_source.hpp"
#include "core/media_format.hpp"
#include "core/media_signature.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::decode_heif;
using transfertphoto::RgbImage;

namespace {

RgbImage heif_of(const std::vector<std::uint8_t>& bytes, unsigned max_side = 0, unsigned min_thumbnail = 0)
{
    MemorySource source;
    source.contents["photo"] = bytes;
    return decode_heif(source, "photo", bytes.size(), max_side, min_thumbnail);
}

RgbImage heif_of(const std::string& name, unsigned max_side = 0, unsigned min_thumbnail = 0)
{
    return heif_of(data_sample(name), max_side, min_thumbnail);
}

} // namespace

TEST_CASE("decode_heif decode l'image principale", "[heif]")
{
    using enum Colour;
    const auto image = heif_of("heif_plain.heic");
    REQUIRE(image.width == 256);
    REQUIRE(image.height == 192);
    CHECK(image.pixels.size() == 256u * 192 * 3);
    CHECK(corners(image) == std::vector{red, green, blue, white});
}

TEST_CASE("decode_heif assemble une grille de tuiles", "[heif]")
{
    using enum Colour;
    // Comme une photo d'iPhone : quatre tuiles, une par quart.
    const auto image = heif_of("heif_grid.heic");
    REQUIRE(image.width == 256);
    REQUIRE(image.height == 192);
    CHECK(corners(image) == std::vector{red, green, blue, white});
    // De part et d'autre des jointures, chaque tuile à sa place.
    CHECK(colour_at(image, 123, 4) == red);
    CHECK(colour_at(image, 132, 4) == green);
    CHECK(colour_at(image, 4, 91) == red);
    CHECK(colour_at(image, 4, 100) == blue);
    CHECK(colour_at(image, 132, 100) == white);
    CHECK(corners(heif_of("heif_grid.heic", 0, 120)) == std::vector{cyan, magenta, yellow, black});
}

TEST_CASE("decode_heif ramene un HEIF 10 bits a 8", "[heif]")
{
    using enum Colour;
    const auto bytes = data_sample("heif_10bit.hif");
    // Le .hif est un HEIF : extension et signature s'accordent.
    CHECK(transfertphoto::format_from_extension("IMG_0001.HIF") == transfertphoto::MediaFormat::heif);
    CHECK(transfertphoto::signature_matches(
        transfertphoto::MediaFormat::heif,
        transfertphoto::format_from_signature(std::as_bytes(std::span(bytes).first(64)))));
    const auto image = heif_of(bytes);
    REQUIRE(image.width == 256);
    REQUIRE(image.height == 192);
    CHECK(corners(image) == std::vector{red, green, blue, white});
}

TEST_CASE("decode_heif prend la vignette quand elle est assez grande", "[heif]")
{
    using enum Colour;
    const auto thumbnail = heif_of("heif_thumbnail.heic", 0, 120);
    REQUIRE(thumbnail.width == 160);
    REQUIRE(thumbnail.height == 120);
    CHECK(corners(thumbnail) == std::vector{cyan, magenta, yellow, black});

    // Sans demande de vignette, l'image entière.
    const auto whole = heif_of("heif_thumbnail.heic");
    REQUIRE(whole.width == 256);
    CHECK(corners(whole) == std::vector{red, green, blue, white});

    // Une vignette trop petite : l'image entière, réduite.
    const auto small = heif_of("heif_small_thumbnail.heic", 160, 120);
    REQUIRE(small.width == 160);
    REQUIRE(small.height == 120);
    CHECK(corners(small) == std::vector{red, green, blue, white});
    CHECK(corners(heif_of("heif_small_thumbnail.heic", 0, 40)) == std::vector{cyan, magenta, yellow, black});
}

TEST_CASE("decode_heif applique irot et imir", "[heif]")
{
    using enum Colour;
    // Un quart de tour à gauche.
    const auto left = heif_of("heif_irot1.heic");
    REQUIRE(left.width == 192);
    REQUIRE(left.height == 256);
    CHECK(corners(left) == std::vector{green, white, red, blue});
    // Sa vignette tourne avec elle.
    const auto left_thumbnail = heif_of("heif_irot1.heic", 0, 120);
    REQUIRE(left_thumbnail.width == 120);
    REQUIRE(left_thumbnail.height == 160);
    CHECK(corners(left_thumbnail) == std::vector{magenta, black, cyan, yellow});

    // Trois quarts de tour à gauche, un à droite.
    const auto right = heif_of("heif_irot3.heic");
    REQUIRE(right.width == 192);
    REQUIRE(right.height == 256);
    CHECK(corners(right) == std::vector{blue, red, white, green});

    const auto mirrored = heif_of("heif_imir0.heic");
    REQUIRE(mirrored.width == 256);
    REQUIRE(mirrored.height == 192);
    CHECK(corners(mirrored) == std::vector{blue, white, red, green});

    const auto both = heif_of("heif_irot1_imir1.heic");
    REQUIRE(both.width == 192);
    REQUIRE(both.height == 256);
    CHECK(corners(both) == std::vector{white, green, blue, red});
}

TEST_CASE("decode_heif n'applique pas l'orientation EXIF en plus", "[heif]")
{
    using enum Colour;
    // irot dit un quart de tour à droite, l'EXIF aussi (6) : un seul quart.
    const auto image = heif_of("heif_exif6.heic");
    REQUIRE(image.width == 192);
    REQUIRE(image.height == 256);
    CHECK(corners(image) == std::vector{blue, red, white, green});
}

TEST_CASE("decode_heif reduit sans jamais agrandir", "[heif]")
{
    using enum Colour;
    const auto small = heif_of("heif_plain.heic", 64);
    REQUIRE(small.width == 64);
    REQUIRE(small.height == 48);
    CHECK(corners(small) == std::vector{red, green, blue, white});

    const auto turned = heif_of("heif_irot1.heic", 64);
    CHECK(turned.width == 48);
    CHECK(turned.height == 64);

    const auto large = heif_of("heif_plain.heic", 4000);
    CHECK(large.width == 256);
    CHECK(large.height == 192);
}

TEST_CASE("decode_heif rend une image vide pour un fichier abime", "[heif]")
{
    CHECK(heif_of(std::vector<std::uint8_t>{}).empty());
    CHECK(heif_of(std::vector<std::uint8_t>(4096, 0xA5)).empty());

    const auto whole = data_sample("heif_plain.heic");
    CHECK(heif_of(std::vector<std::uint8_t>(whole.begin(), whole.begin() + 200)).empty());
    // L'image coupée en route.
    CHECK(heif_of(std::vector<std::uint8_t>(whole.begin(), whole.end() - 1000)).empty());

    // Les données de l'image brouillées : n'importe quoi ou rien, mais ni
    // plantage ni débordement (les sanitizers le disent).
    const auto mdat = std::search(whole.begin(), whole.end(), std::begin("mdat"), std::end("mdat") - 1);
    REQUIRE(mdat != whole.end());
    auto scrambled = whole;
    for (auto i = static_cast<std::size_t>(mdat - whole.begin()) + 40; i < scrambled.size(); ++i)
        scrambled[i] = static_cast<std::uint8_t>(i * 151 + 7);
    const auto image = heif_of(scrambled);
    if (!image.empty())
        CHECK(image.pixels.size() == std::size_t{image.width} * image.height * 3);
}

TEST_CASE("decode_heif rend une image vide quand la source lache", "[heif]")
{
    const auto whole = data_sample("heif_plain.heic");
    const auto mdat = std::search(whole.begin(), whole.end(), std::begin("mdat"), std::end("mdat") - 1);
    REQUIRE(mdat != whole.end());
    {
        FailingSource source(whole, 0);
        CHECK(decode_heif(source, "photo", whole.size(), 0).empty());
    }
    // Les boîtes lues, l'image non.
    {
        FailingSource source(whole, static_cast<std::uint64_t>(mdat - whole.begin()) + 8);
        CHECK(decode_heif(source, "photo", whole.size(), 0).empty());
    }
}

TEST_CASE("decode_heif s'arrete sur demande", "[heif]")
{
    MemorySource source;
    source.contents["photo"] = data_sample("heif_plain.heic");
    std::stop_source stop;
    stop.request_stop();
    CHECK(decode_heif(source, "photo", source.contents["photo"].size(), 0, 0, stop.get_token()).empty());
}

TEST_CASE("decode_heif lit une photo au nom accentue sur disque", "[heif]")
{
    using enum Colour;
    const TempDir dir;
    const auto bytes = data_sample("heif_plain.heic");
    write_file(dir.path() / utf8_path("Été/IMG_é.HEIC"),
               std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    transfertphoto::DirectorySource source(dir.path());
    CHECK(corners(decode_heif(source, "Été/IMG_é.HEIC", bytes.size(), 0)) == std::vector{red, green, blue, white});
}
