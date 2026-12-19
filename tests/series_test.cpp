// Les séries, sur des suites fabriquées : les empreintes sont posées à la
// main, à un nombre de bits près les unes des autres, sans image.

#include "core/series.hpp"

#include "core/local_date_time.hpp"
#include "core/media_format.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using transfertphoto::find_series;
using transfertphoto::LocalDateTime;
using transfertphoto::MediaFormat;
using transfertphoto::PhotoSeries;
using transfertphoto::SeriesCandidate;

namespace {

constexpr std::uint64_t base = 0x0123'4567'89ab'cdefULL;

// L'empreinte de départ, ses bits de rang first à first + count - 1 inversés.
std::uint64_t flipped(unsigned first, unsigned count)
{
    std::uint64_t value = base;
    for (unsigned bit = first; bit < first + count; ++bit)
        value ^= std::uint64_t{1} << bit;
    return value;
}

LocalDateTime at(int year, unsigned second, std::uint32_t nanosecond = 0)
{
    LocalDateTime date;
    date.year = year;
    date.month = 6;
    date.day = 14;
    date.hour = 10;
    date.minute = 30;
    date.second = second;
    date.nanosecond = nanosecond;
    return date;
}

SeriesCandidate photo(std::string_view path, LocalDateTime date, std::optional<std::uint64_t> fingerprint,
                      MediaFormat format = MediaFormat::jpeg)
{
    return {path, format, date, fingerprint};
}

// Les indices des photos de chaque série, prise de vue après prise de vue.
std::vector<std::vector<std::size_t>> photos_of(const std::vector<PhotoSeries>& found)
{
    std::vector<std::vector<std::size_t>> result;
    for (const auto& series : found) {
        auto& indices = result.emplace_back();
        for (const auto& shot : series.shots)
            indices.push_back(shot.photo);
    }
    return result;
}

using Expected = std::vector<std::vector<std::size_t>>;

} // namespace

TEST_CASE("find_series: no photo, one photo, no series")
{
    CHECK(find_series({}, 10).empty());
    const std::vector one{photo("a.jpg", at(2026, 0), base)};
    CHECK(find_series(one, 10).empty());
}

TEST_CASE("find_series: a clear series then a different photo")
{
    const std::vector list{
        photo("a.jpg", at(2026, 0), base),
        photo("b.jpg", at(2026, 1), flipped(0, 3)),
        photo("c.jpg", at(2026, 2), flipped(1, 3)),
        photo("d.jpg", at(2026, 3), ~base),
    };
    CHECK(photos_of(find_series(list, 10)) == Expected{{0, 1, 2}});
}

TEST_CASE("find_series: a different photo cuts the chain in two")
{
    const std::vector list{
        photo("a.jpg", at(2026, 0), base),
        photo("b.jpg", at(2026, 1), flipped(0, 2)),
        photo("c.jpg", at(2026, 2), ~base),
        photo("d.jpg", at(2026, 3), flipped(10, 4)),
        photo("e.jpg", at(2026, 4), flipped(11, 4)),
        photo("f.jpg", at(2026, 5), flipped(40, 20)),
    };
    CHECK(photos_of(find_series(list, 10)) == Expected{{0, 1}, {3, 4}});
}

TEST_CASE("find_series: a drifting chain stays one series")
{
    // Chaque photo à 4 bits de la précédente ; la première et la dernière à
    // 16, au-delà du seuil.
    const std::vector list{
        photo("a.jpg", at(2026, 0), flipped(0, 0)),
        photo("b.jpg", at(2026, 1), flipped(0, 4)),
        photo("c.jpg", at(2026, 2), flipped(0, 8)),
        photo("d.jpg", at(2026, 3), flipped(0, 12)),
        photo("e.jpg", at(2026, 4), flipped(0, 16)),
    };
    CHECK(photos_of(find_series(list, 6)) == Expected{{0, 1, 2, 3, 4}});
}

TEST_CASE("find_series: the threshold is included")
{
    const std::vector list{
        photo("a.jpg", at(2026, 0), base),
        photo("b.jpg", at(2026, 1), flipped(0, 6)),
    };
    CHECK(photos_of(find_series(list, 6)) == Expected{{0, 1}});
    CHECK(find_series(list, 5).empty());
}

TEST_CASE("find_series: shooting order, fraction of a second included, then path")
{
    // Donnés dans le désordre. Dans l'ordre de prise de vue : z, y, x, w ;
    // x et w ont la même date, l'ordre des chemins les départage. w et z se
    // ressemblent mais ne se suivent pas.
    const std::vector list{
        photo("x.jpg", at(2026, 5, 0), flipped(20, 30)),
        photo("w.jpg", at(2026, 5, 0), base),
        photo("y.jpg", at(2026, 4, 900'000'000), flipped(20, 28)),
        photo("z.jpg", at(2026, 4, 100'000'000), base),
    };
    // Rangés : z (3), y (2), w (1), x (0). y et w diffèrent de 28 bits.
    // Sans la fraction de seconde, y passerait devant z.
    CHECK(photos_of(find_series(list, 10)) == Expected{});

    std::vector<SeriesCandidate> close = list;
    close[1].fingerprint = flipped(20, 24); // w à 4 bits de y, à 6 de x
    CHECK(photos_of(find_series(close, 10)) == Expected{{2, 1, 0}});
}

TEST_CASE("find_series: no limit on the time between two photos")
{
    const std::vector list{
        photo("a.jpg", at(2019, 0), base),
        photo("b.jpg", at(2026, 0), flipped(0, 2)),
    };
    CHECK(photos_of(find_series(list, 10)) == Expected{{0, 1}});
}

TEST_CASE("find_series: videos are left out and do not cut the chain")
{
    const std::vector list{
        photo("a.jpg", at(2026, 0), base),
        photo("b.mp4", at(2026, 1), ~base, MediaFormat::mp4),
        photo("c.mov", at(2026, 2), base, MediaFormat::mov),
        photo("d.jpg", at(2026, 3), flipped(0, 2)),
    };
    CHECK(photos_of(find_series(list, 10)) == Expected{{0, 3}});
}

TEST_CASE("find_series: a photo without fingerprint cuts the chain")
{
    const std::vector list{
        photo("a.jpg", at(2026, 0), base),
        photo("b.jpg", at(2026, 1), flipped(0, 1)),
        photo("c.jpg", at(2026, 2), std::nullopt),
        photo("d.jpg", at(2026, 3), flipped(0, 2)),
        photo("e.jpg", at(2026, 4), flipped(0, 3)),
    };
    CHECK(photos_of(find_series(list, 10)) == Expected{{0, 1}, {3, 4}});
}

TEST_CASE("find_series: a photo dated by its fallback date is ordered by it")
{
    // Une date qui ne donne que le jour (lue dans le nom) vaut minuit : la
    // photo passe en tête de ce jour, près de celles qu'elle suit vraiment.
    LocalDateTime day_only;
    day_only.year = 2026;
    day_only.month = 6;
    day_only.day = 14;
    const std::vector list{
        photo("a.jpg", at(2026, 0), ~base),
        photo("IMG-20260614-WA0001.jpg", day_only, base),
        photo("b.jpg", at(2026, 1), flipped(0, 2)),
    };
    // Rangés : WA0001 (1), a (0), b (2) ; a coupe la chaîne.
    CHECK(find_series(list, 10).empty());

    std::vector<SeriesCandidate> before = list;
    before[1].date = at(2026, 0, 500'000'000); // entre a et b
    CHECK(photos_of(find_series(before, 10)) == Expected{{1, 2}});
}

TEST_CASE("find_series: a RAW and its JPEG count as one shot")
{
    const std::vector list{
        photo("DCIM/IMG_0001.CR3", at(2026, 0), ~base, MediaFormat::cr3),
        photo("DCIM/IMG_0001.JPG", at(2026, 0), base),
        photo("DCIM/IMG_0002.cr3", at(2026, 1), flipped(0, 2), MediaFormat::cr3),
        photo("DCIM/img_0002.jpg", at(2026, 1), flipped(0, 3)),
    };
    // L'empreinte du RAW n'est pas prise quand la photo en a une : celle du
    // premier RAW est très loin.
    const auto found = find_series(list, 10);
    REQUIRE(found.size() == 1);
    REQUIRE(found[0].shots.size() == 2);
    CHECK(found[0].shots[0].photo == 1);
    CHECK(found[0].shots[0].raw == std::optional<std::size_t>{0});
    CHECK(found[0].shots[1].photo == 3);
    CHECK(found[0].shots[1].raw == std::optional<std::size_t>{2});
}

TEST_CASE("find_series: a pair without the JPEG fingerprint takes the RAW one")
{
    const std::vector list{
        photo("IMG_0001.NEF", at(2026, 0), base, MediaFormat::nef),
        photo("IMG_0001.JPG", at(2026, 0), std::nullopt),
        photo("IMG_0002.JPG", at(2026, 1), flipped(0, 2)),
    };
    const auto found = find_series(list, 10);
    REQUIRE(found.size() == 1);
    REQUIRE(found[0].shots.size() == 2);
    CHECK(found[0].shots[0].photo == 1);
    CHECK(found[0].shots[0].raw == std::optional<std::size_t>{0});
    CHECK(found[0].shots[1].photo == 2);
    CHECK_FALSE(found[0].shots[1].raw);
}

TEST_CASE("find_series: no pair across folders, nor between two RAW or two JPEG")
{
    const std::vector list{
        photo("a/IMG_0001.CR3", at(2026, 0), base, MediaFormat::cr3),
        photo("b/IMG_0001.JPG", at(2026, 1), flipped(0, 1)),
        photo("b/IMG_0001.HEIC", at(2026, 2), flipped(0, 2), MediaFormat::heif),
        photo("c/IMG_0001.CR3", at(2026, 3), flipped(0, 3), MediaFormat::cr3),
        photo("c/IMG_0001.DNG", at(2026, 4), flipped(0, 4), MediaFormat::dng),
    };
    const auto found = find_series(list, 10);
    CHECK(photos_of(found) == Expected{{0, 1, 2, 3, 4}});
    for (const auto& shot : found.at(0).shots)
        CHECK_FALSE(shot.raw);
}

TEST_CASE("find_series: a RAW pairs with the first other photo by path")
{
    // IMG_0001.HEIC passe avant IMG_0001.JPG dans l'ordre des octets.
    const std::vector list{
        photo("IMG_0001.JPG", at(2026, 1), flipped(0, 2)),
        photo("IMG_0001.HEIC", at(2026, 0), base, MediaFormat::heif),
        photo("IMG_0001.CR3", at(2026, 0), ~base, MediaFormat::cr3),
    };
    const auto found = find_series(list, 10);
    REQUIRE(found.size() == 1);
    REQUIRE(found[0].shots.size() == 2);
    CHECK(found[0].shots[0].photo == 1);
    CHECK(found[0].shots[0].raw == std::optional<std::size_t>{2});
    CHECK(found[0].shots[1].photo == 0);
    CHECK_FALSE(found[0].shots[1].raw);
}

TEST_CASE("series_threshold: strict 6, normal 10, wide 16 bits")
{
    using transfertphoto::series_threshold;
    using transfertphoto::SeriesStrictness;
    STATIC_CHECK(series_threshold(SeriesStrictness::strict) == 6);
    STATIC_CHECK(series_threshold(SeriesStrictness::normal) == 10);
    STATIC_CHECK(series_threshold(SeriesStrictness::wide) == 16);

    // Deux photos à 8 bits l'une de l'autre, puis une troisième à 13 de la
    // deuxième : chaque cran coupe ailleurs.
    const std::vector list{
        photo("IMG_0001.JPG", at(2026, 0), base),
        photo("IMG_0002.JPG", at(2026, 1), flipped(0, 8)),
        photo("IMG_0003.JPG", at(2026, 2), flipped(0, 21)),
    };
    CHECK(find_series(list, series_threshold(SeriesStrictness::strict)).empty());
    CHECK(photos_of(find_series(list, series_threshold(SeriesStrictness::normal))) == Expected{{0, 1}});
    CHECK(photos_of(find_series(list, series_threshold(SeriesStrictness::wide))) == Expected{{0, 1, 2}});
}
