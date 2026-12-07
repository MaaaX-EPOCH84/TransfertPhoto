#include "core/preview.hpp"

#include "exif_samples.hpp"
#include "memory_source.hpp"
#include "raw_samples.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::largest_preview;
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

TEST_CASE("un TIFF rend sa vignette integree et son orientation")
{
    const auto photo = tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), 6);
    const auto preview = read(photo);
    CHECK(preview.jpeg == sample_thumbnail());
    CHECK(preview.orientation == 6);
    CHECK_FALSE(preview.source_error);
}

TEST_CASE("un PNG rend l'orientation de son bloc eXIf")
{
    for (unsigned orientation = 1; orientation <= 8; ++orientation) {
        INFO(orientation);
        const auto photo = png_with_tiff(tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), orientation));
        CHECK(read(photo).orientation == orientation);
    }
}

TEST_CASE("un GIF n'a ni vignette ni orientation, sans erreur")
{
    // Un GIF d'un pixel : en-tête, écran logique, palette de deux couleurs,
    // image, données LZW minimales, fin.
    const std::vector<std::uint8_t> gif{'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0,
                                        0, 0, 0, 0xFF, 0xFF, 0xFF,
                                        0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0,
                                        2, 2, 0x44, 0x01, 0, 0x3B};
    const auto preview = read(gif);
    CHECK(preview.jpeg.empty());
    CHECK(preview.orientation == 1);
    CHECK_FALSE(preview.source_error);
}

// RAW fabriqués : la structure et les aperçus, aucune donnée de capteur.

TEST_CASE("un DNG rend son apercu JPEG par bandes et son orientation")
{
    const auto large = jpeg_sized(1024, 768);
    const auto photo = dng_with_preview(large, 1024, 768, 6);
    for (const unsigned min_side : {120U, largest_preview}) {
        INFO(min_side);
        const auto preview = read(photo, min_side);
        CHECK(preview.jpeg == large);
        CHECK(preview.width == 1024);
        CHECK(preview.height == 768);
        CHECK(preview.orientation == 6);
    }
}

TEST_CASE("un CR2 rend sa vignette pour la grille, son grand apercu pour la vue en grand")
{
    const auto large = jpeg_sized(1620, 1080);
    const auto photo = cr2_with_previews(large, 1620, 1080, sample_thumbnail(), 8);
    const auto small = read(photo);
    CHECK(small.jpeg == sample_thumbnail());
    CHECK(small.orientation == 8);
    const auto big = read(photo, largest_preview);
    CHECK(big.jpeg == large);
    CHECK(big.width == 1620);
    CHECK(big.orientation == 8);
}

TEST_CASE("un RAW a sous-IFD rend ses deux apercus selon la taille demandee")
{
    const auto large = jpeg_sized(1600, 1200);
    const auto photo = tiff_raw_with_previews(large, sample_thumbnail(), 3);
    CHECK(read(photo).jpeg == sample_thumbnail());
    CHECK(read(photo, 161).jpeg == large);
    CHECK(read(photo, largest_preview).jpeg == large);
    CHECK(read(photo).orientation == 3);
}

TEST_CASE("un RW2 rend l'apercu de sa balise PreviewImage")
{
    const auto large = jpeg_sized(1920, 1440);
    const auto preview = read(rw2_with_preview(large), largest_preview);
    CHECK(preview.jpeg == large);
    CHECK(preview.width == 1920);
}

TEST_CASE("un RAF rend la vignette et le JPEG embarques, et l'orientation qu'il porte")
{
    // Le JPEG embarqué porte l'EXIF de la photo, et sa vignette.
    const auto embedded =
        jpeg_sized_with_tiff(1920, 1280, tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), 6));
    const auto photo = raf_with_preview(embedded);
    const auto small = read(photo);
    CHECK(small.jpeg == sample_thumbnail());
    CHECK(small.orientation == 6);
    const auto big = read(photo, largest_preview);
    CHECK(big.jpeg == embedded);
    CHECK(big.width == 1920);
    CHECK(big.orientation == 6);
}

TEST_CASE("un CR3 rend THMB pour la grille et PRVW pour la vue en grand")
{
    const auto large = jpeg_sized(1620, 1080);
    const auto photo = cr3_with_previews(large, 1620, 1080, sample_thumbnail(), 160, 120, 6);
    const auto small = read(photo);
    CHECK(small.jpeg == sample_thumbnail());
    CHECK(small.orientation == 6);
    const auto big = read(photo, largest_preview);
    CHECK(big.jpeg == large);
    CHECK(big.width == 1620);
    CHECK(big.height == 1080);
}

TEST_CASE("un RAW sans apercu n'en rend pas, sans erreur")
{
    TiffBuilder tiff;
    const std::vector<std::uint8_t> sensor(16, 0x10);
    const auto sensor_at = tiff.block(sensor);
    const auto ifd0 = tiff.ifd({long_entry(tag_image_width, 4), long_entry(tag_image_length, 4),
                                short_entry(tag_compression, 1), long_entry(tag_strip_offsets, sensor_at),
                                long_entry(tag_strip_byte_counts, 16)});
    const auto preview = read(tiff.finish(ifd0), largest_preview);
    CHECK(preview.jpeg.empty());
    CHECK_FALSE(preview.source_error);
}

TEST_CASE("un apercu qui n'est pas un JPEG est ecarte au profit du suivant")
{
    // Le grand aperçu désigné est un TIFF qu'Exiv2 sait mesurer : ce n'est
    // pas un JPEG, la vignette sert.
    TiffBuilder not_jpeg;
    const auto ifd = not_jpeg.ifd({long_entry(tag_image_width, 1600), long_entry(tag_image_length, 1200)});
    const auto photo = tiff_raw_with_previews(not_jpeg.finish(ifd), sample_thumbnail());
    CHECK(read(photo, largest_preview).jpeg == sample_thumbnail());
}

TEST_CASE("un RAW tronque ne rend pas d'apercu et ne fait rien tomber")
{
    const auto large = jpeg_sized(1620, 1080);
    for (auto photo : {cr2_with_previews(large, 1620, 1080, sample_thumbnail()),
                       cr3_with_previews(large, 1620, 1080, sample_thumbnail(), 160, 120),
                       raf_with_preview(large), dng_with_preview(large, 1620, 1080)}) {
        // Coupé au milieu de l'aperçu : les décalages pointent au-delà de la fin.
        photo.resize(photo.size() - large.size() / 2);
        const auto preview = read(photo, largest_preview);
        CHECK((preview.jpeg.empty() || preview.jpeg != large));
    }
}
