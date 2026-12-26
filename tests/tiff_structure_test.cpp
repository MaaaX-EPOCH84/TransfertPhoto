#include "core/tiff_structure.hpp"

#include "exif_samples.hpp"
#include "raw_samples.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::load_tiff_structure;
using transfertphoto::tiff_value_limit;

namespace {

// Ce que le parcours demande d'un fichier, plage par plage.
struct Loads {
    const std::vector<std::uint8_t>& file;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    bool failing = false;

    bool run()
    {
        return load_tiff_structure(file.size(), [this](std::uint64_t offset, std::uint64_t count) {
            // Jamais une plage qui commence hors du fichier.
            CHECK(offset < file.size());
            if (failing || offset >= file.size())
                return static_cast<const std::uint8_t*>(nullptr);
            ranges.emplace_back(offset, std::min<std::uint64_t>(count, file.size() - offset));
            // Une copie à part : lire au-delà de ce qui est demandé se verrait
            // sous les sanitizers.
            copies.emplace_back(file.begin() + static_cast<std::ptrdiff_t>(offset),
                                file.begin() + static_cast<std::ptrdiff_t>(offset + ranges.back().second));
            return static_cast<const std::uint8_t*>(copies.back().data());
        });
    }

    std::uint64_t total() const
    {
        std::uint64_t sum = 0;
        for (const auto& [offset, count] : ranges)
            sum += count;
        return sum;
    }

    bool covers(std::uint64_t offset, std::uint64_t count) const
    {
        return std::ranges::any_of(ranges, [&](const auto& range) {
            return range.first <= offset && offset + count <= range.first + range.second;
        });
    }

    std::vector<std::vector<std::uint8_t>> copies;
};

} // namespace

TEST_CASE("structure TIFF : les repertoires et leurs valeurs, pas l'image")
{
    TiffBuilder tiff;
    const std::vector<std::uint8_t> sensor(500'000, 0x33);
    const std::vector<std::uint8_t> date{'2', '0', '2', '3', ':', '1', '2', ':', '2', '5', ' ',
                                         '1', '8', ':', '0', '4', ':', '0', '0', 0};
    const auto sensor_at = tiff.block(sensor);
    const auto date_at = tiff.block(date);
    const auto thumbnail_at = tiff.block(sample_thumbnail());
    const auto thumbnail_size = static_cast<std::uint32_t>(sample_thumbnail().size());
    const auto exif = tiff.ifd({{tag_date_time_original, 2, 20, date_at}});
    const auto ifd1 = tiff.ifd({long_entry(tag_jpeg_offset, thumbnail_at), long_entry(tag_jpeg_length, thumbnail_size)});
    const auto sub = tiff.ifd({long_entry(tag_image_width, 4)});
    const auto ifd0 = tiff.ifd({long_entry(tag_strip_offsets, sensor_at),
                                long_entry(tag_strip_byte_counts, static_cast<std::uint32_t>(sensor.size())),
                                long_entry(tag_sub_ifds, sub), long_entry(0x8769, exif)},
                               ifd1);
    const auto file = tiff.finish(ifd0);

    Loads loads{file, {}, false, {}};
    CHECK(loads.run());
    CHECK(loads.covers(date_at, 20));
    CHECK(loads.covers(thumbnail_at, thumbnail_size));
    CHECK(loads.covers(sub, 2 + 12 + 4));
    CHECK_FALSE(loads.covers(sensor_at, 1));
    CHECK(loads.total() < 10'000 + thumbnail_size);
}

TEST_CASE("structure TIFF : une valeur demesuree ne se lit que par son debut")
{
    TiffBuilder tiff;
    const std::vector<std::uint8_t> blob(tiff_value_limit * 3, 0x44);
    const auto blob_at = tiff.block(blob);
    const auto file =
        tiff.finish(tiff.ifd({{0x002E, tiff_undefined, static_cast<std::uint32_t>(blob.size()), blob_at}}));
    Loads loads{file, {}, false, {}};
    CHECK(loads.run());
    CHECK(loads.covers(blob_at, tiff_value_limit));
    CHECK(loads.total() < tiff_value_limit + 1000);
}

TEST_CASE("structure TIFF : gros-boutiste aussi")
{
    std::vector<std::uint8_t> file{'M', 'M', 0, 0x2A, 0, 0, 0, 8, 0, 1};
    // DateTime, ASCII, 20 octets à l'octet 26 ; pas de répertoire suivant.
    const std::vector<std::uint8_t> entry{0x01, 0x32, 0, 2, 0, 0, 0, 20, 0, 0, 0, 26, 0, 0, 0, 0};
    file.insert(file.end(), entry.begin(), entry.end());
    file.resize(46, 'x');
    Loads loads{file, {}, false, {}};
    CHECK(loads.run());
    CHECK(loads.covers(26, 20));
}

TEST_CASE("structure TIFF : un fichier abime ne fait ni tourner en rond ni sortir du fichier")
{
    SECTION("un repertoire qui se suit lui-meme")
    {
        TiffBuilder tiff;
        const auto file = tiff.finish(tiff.ifd({long_entry(tag_image_width, 4)}, 8));
        Loads loads{file, {}, false, {}};
        CHECK(loads.run());
        CHECK(loads.ranges.size() < 10);
    }
    SECTION("des decalages hors du fichier")
    {
        TiffBuilder tiff;
        const auto file = tiff.finish(tiff.ifd({{tag_sub_ifds, tiff_long, 0xFFFFFFFF, 0xFFFFFF00},
                                                long_entry(tag_jpeg_offset, 0xFFFFFFF0),
                                                long_entry(tag_jpeg_length, 0xFFFFFFF0),
                                                {0x8769, tiff_long, 1, 0xFFFFFFFE}},
                                               0xFFFFFFFF));
        Loads loads{file, {}, false, {}};
        CHECK(loads.run());
    }
    SECTION("une liste de sous-repertoires qui depasse la fin")
    {
        TiffBuilder tiff;
        const auto file = tiff.finish(tiff.ifd({{tag_sub_ifds, tiff_long, 0x40000001, 20}}));
        Loads loads{file, {}, false, {}};
        CHECK(loads.run());
    }
    SECTION("coupe partout")
    {
        const auto whole = tiff_raw_with_previews(jpeg_sized(1600, 1200), sample_thumbnail());
        for (std::size_t size = 0; size < whole.size(); size += 7) {
            const std::vector<std::uint8_t> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size));
            Loads loads{cut, {}, false, {}};
            (void)loads.run();
        }
    }
}

TEST_CASE("structure TIFF : le reste se lit en entier")
{
    for (const auto& file : {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>{'I', 'I', 0x2A, 0},
                             bare_jpeg(), std::vector<std::uint8_t>(100, 0),
                             // Un BigTIFF.
                             std::vector<std::uint8_t>{'I', 'I', 0x2B, 0, 8, 0, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0},
                             // Un premier répertoire hors du fichier.
                             std::vector<std::uint8_t>{'I', 'I', 0x2A, 0, 0xFF, 0xFF, 0, 0}}) {
        Loads loads{file, {}, false, {}};
        CHECK_FALSE(loads.run());
    }
    const auto tiff = tiff_with_capture_date("2023:12:25 18:04:00");
    Loads loads{tiff, {}, true, {}};
    CHECK_FALSE(loads.run());
}
