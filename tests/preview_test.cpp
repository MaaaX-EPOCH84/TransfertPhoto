#include "core/preview.hpp"

#include "exif_samples.hpp"
#include "memory_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::PhotoPreview;
using transfertphoto::read_embedded_preview;

namespace {

PhotoPreview read(const std::vector<std::uint8_t>& content, unsigned min_side = 120)
{
    MemorySource source;
    source.contents["photo"] = content;
    return read_embedded_preview(source, "photo", content.size(), min_side);
}

} // namespace

TEST_CASE("la vignette integree d'un JPEG se lit telle quelle, avec ses dimensions")
{
    const auto photo = jpeg_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail()));
    const auto preview = read(photo);
    CHECK(preview.jpeg == sample_thumbnail());
    CHECK(preview.width == 160);
    CHECK(preview.height == 120);
    CHECK(preview.orientation == 1);
    CHECK_FALSE(preview.source_error);
}

TEST_CASE("l'orientation EXIF accompagne la vignette")
{
    for (unsigned orientation = 1; orientation <= 8; ++orientation) {
        INFO(orientation);
        const auto photo = jpeg_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), orientation));
        CHECK(read(photo).orientation == orientation);
    }
    // Une valeur hors de 1 à 8 compte comme absente.
    const auto odd = jpeg_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), 9));
    CHECK(read(odd).orientation == 1);
}

TEST_CASE("faute d'une vignette assez grande, la plus grande sert")
{
    const auto photo = jpeg_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail()));
    CHECK(read(photo, 1000).jpeg == sample_thumbnail());
}

TEST_CASE("une photo sans vignette n'en rend pas, sans erreur")
{
    const auto preview = read(jpeg_with_capture_date("2023:12:25 18:04:00"));
    CHECK(preview.jpeg.empty());
    CHECK(preview.orientation == 1);
    CHECK_FALSE(preview.source_error);
    CHECK(read(bare_jpeg()).jpeg.empty());
    const std::string text = "pas une photo";
    CHECK(read({text.begin(), text.end()}).jpeg.empty());
}

TEST_CASE("une source qui lache se signale pour une vignette")
{
    const auto photo = jpeg_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail()));
    MemorySource source;
    source.contents["photo"] = photo;
    source.failing.insert("photo");
    const auto preview = read_embedded_preview(source, "photo", photo.size());
    CHECK(preview.jpeg.empty());
    CHECK(preview.source_error == std::errc::io_error);
}

TEST_CASE("un EXIF abime ne donne pas de vignette et ne fait rien tomber")
{
    auto tiff = tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail());
    tiff[8] = 0xFF; // nombre d'entrées de l'IFD0 démesuré
    tiff[9] = 0xFF;
    CHECK(read(jpeg_with_tiff(tiff)).jpeg.empty());
    CHECK(read(tiff).jpeg.empty());
}
