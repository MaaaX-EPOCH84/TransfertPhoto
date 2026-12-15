// L'image d'aperçu d'une vidéo, lue par une source.
//
// Les échantillons tests/data/video_*, faits par ffmpeg 6.1 (libx264,
// libx265, mpeg4, mjpeg), 64 × 48 à 10 images par seconde :
// - video_seconds.* : 6 s, une couleur par seconde (rouge, vert, bleu,
//   jaune, magenta, cyan) et une image-clé par seconde, dans chacun des
//   conteneurs de la liste ;
// - video_short.mp4 : 2 s, une couleur et une image-clé par demi-seconde
//   (rouge, vert, bleu, jaune) ;
// - video_onekey.mp4 : comme video_seconds.mp4, mais une seule image-clé,
//   au début ;
// - video_rotated_*.mp4 : 1 s, quatre quarts (rouge en haut à gauche, vert
//   en haut à droite, bleu en bas à gauche, blanc en bas à droite), remuxés
//   par -display_rotation 90, 180, 270, et 90 avec -display_hflip ;
// - video_anamorphic.mkv : 32 × 48 en pixels deux fois plus larges que
//   hauts, rouge à gauche et bleu à droite.
// Les coins attendus des vidéos tournées sont ceux que rend ffmpeg quand il
// redresse lui-même la vidéo.

#include "core/video_frame.hpp"

#include "memory_source.hpp"
#include "test_files.hpp"

#include "core/directory_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace test_support;
using transfertphoto::read_video_frame;
using transfertphoto::RgbImage;

namespace {

std::vector<std::uint8_t> sample(const std::string& name)
{
    const auto path = std::filesystem::path(TEST_DATA_DIR) / name;
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

RgbImage frame_of(const std::vector<std::uint8_t>& bytes, unsigned max_side = 0)
{
    MemorySource source;
    source.contents["video"] = bytes;
    return read_video_frame(source, "video", bytes.size(), max_side);
}

RgbImage frame_of(const std::string& name, unsigned max_side = 0)
{
    return frame_of(sample(name), max_side);
}

enum class Colour { red, green, blue, yellow, magenta, cyan, white, other };

// La couleur d'un pixel, avec la marge qu'il faut à une image compressée.
Colour colour_at(const RgbImage& image, unsigned x, unsigned y)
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
    static constexpr Colour by_bits[8] = {Colour::other, Colour::blue,    Colour::green, Colour::cyan,
                                          Colour::red,   Colour::magenta, Colour::yellow, Colour::white};
    return by_bits[r * 4 + g * 2 + b];
}

Colour centre(const RgbImage& image)
{
    return colour_at(image, image.width / 2, image.height / 2);
}

// Les quatre coins, un peu en retrait : haut gauche, haut droit, bas
// gauche, bas droit.
std::vector<Colour> corners(const RgbImage& image)
{
    const unsigned right = image.width - 5;
    const unsigned bottom = image.height - 5;
    return {colour_at(image, 4, 4), colour_at(image, right, 4), colour_at(image, 4, bottom),
            colour_at(image, right, bottom)};
}

// Une source qui lâche au-delà d'un certain octet : téléphone débranché,
// carte arrachée.
class FailingSource final : public transfertphoto::Source {
public:
    FailingSource(std::vector<std::uint8_t> bytes, std::uint64_t limit) : bytes_(std::move(bytes)), limit_(limit) {}

    std::string display_name() const override { return "lâche"; }
    bool is_available() const override { return true; }
    transfertphoto::ScanResult scan(const std::function<void(const transfertphoto::SourceEntry&)>&,
                                    std::stop_token) override
    {
        return {};
    }
    std::size_t read_range(std::string_view, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        if (offset + buffer.size() > limit_) {
            error = std::make_error_code(std::errc::io_error);
            return 0;
        }
        error.clear();
        if (offset >= bytes_.size())
            return 0;
        const auto count = std::min<std::size_t>(buffer.size(), bytes_.size() - static_cast<std::size_t>(offset));
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), count,
                    reinterpret_cast<std::uint8_t*>(buffer.data()));
        return count;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::uint64_t limit_;
};

} // namespace

TEST_CASE("read_video_frame prend l'image-cle de 3 s dans chaque conteneur", "[video_frame]")
{
    for (const char* name : {"video_seconds.mp4", "video_seconds.mov", "video_seconds.m4v", "video_seconds.avi",
                             "video_seconds_mjpeg.avi", "video_seconds.mkv", "video_seconds.mts",
                             "video_seconds.3gp"}) {
        INFO(name);
        const auto image = frame_of(name);
        REQUIRE_FALSE(image.empty());
        CHECK(image.width == 64);
        CHECK(image.height == 48);
        CHECK(image.pixels.size() == 64u * 48 * 3);
        // La quatrième seconde, jaune.
        CHECK(centre(image) == Colour::yellow);
    }
}

TEST_CASE("read_video_frame prend le milieu d'une video de moins de 3 s", "[video_frame]")
{
    // 2 s : l'image-clé de 1 s, la troisième demi-seconde, bleue.
    CHECK(centre(frame_of("video_short.mp4")) == Colour::blue);
}

TEST_CASE("read_video_frame se rabat sur l'image-cle d'avant", "[video_frame]")
{
    // Aucune image-clé après 3 s : celle du début, rouge.
    CHECK(centre(frame_of("video_onekey.mp4")) == Colour::red);
}

TEST_CASE("read_video_frame redresse selon la matrice d'affichage", "[video_frame]")
{
    using enum Colour;
    const auto plain = frame_of("video_rotated_90.mp4");
    REQUIRE(plain.width == 48);
    REQUIRE(plain.height == 64);
    CHECK(corners(plain) == std::vector{green, white, red, blue});

    const auto half_turn = frame_of("video_rotated_180.mp4");
    REQUIRE(half_turn.width == 64);
    REQUIRE(half_turn.height == 48);
    CHECK(corners(half_turn) == std::vector{white, blue, green, red});

    const auto three_quarters = frame_of("video_rotated_270.mp4");
    REQUIRE(three_quarters.width == 48);
    REQUIRE(three_quarters.height == 64);
    CHECK(corners(three_quarters) == std::vector{blue, red, white, green});

    const auto mirrored = frame_of("video_rotated_90_hflip.mp4");
    REQUIRE(mirrored.width == 48);
    REQUIRE(mirrored.height == 64);
    CHECK(corners(mirrored) == std::vector{white, green, blue, red});
}

TEST_CASE("read_video_frame respecte les pixels non carres", "[video_frame]")
{
    const auto image = frame_of("video_anamorphic.mkv");
    REQUIRE(image.width == 64);
    REQUIRE(image.height == 48);
    CHECK(colour_at(image, 8, 24) == Colour::red);
    CHECK(colour_at(image, 56, 24) == Colour::blue);
}

TEST_CASE("read_video_frame reduit sans jamais agrandir", "[video_frame]")
{
    const auto small = frame_of("video_seconds.mp4", 32);
    CHECK(small.width == 32);
    CHECK(small.height == 24);
    CHECK(centre(small) == Colour::yellow);

    const auto turned = frame_of("video_rotated_90.mp4", 32);
    CHECK(turned.width == 24);
    CHECK(turned.height == 32);

    const auto large = frame_of("video_seconds.mp4", 1000);
    CHECK(large.width == 64);
    CHECK(large.height == 48);
}

TEST_CASE("read_video_frame rend une image vide pour un fichier abime", "[video_frame]")
{
    CHECK(frame_of(std::vector<std::uint8_t>{}).empty());
    CHECK(frame_of(std::vector<std::uint8_t>(4096, 0xA5)).empty());

    const auto whole = sample("video_seconds.mp4");
    // Coupé dans son index (moov est en tête) : rien ne s'ouvre.
    CHECK(frame_of(std::vector<std::uint8_t>(whole.begin(), whole.begin() + 200)).empty());

    // Les données des images brouillées : le décodeur peut rendre n'importe
    // quoi ou rien, mais ni planter ni déborder (les sanitizers le disent).
    const auto mdat = std::search(whole.begin(), whole.end(), std::begin("mdat"), std::end("mdat") - 1);
    REQUIRE(mdat != whole.end());
    auto scrambled = whole;
    for (auto i = static_cast<std::size_t>(mdat - whole.begin()) + 8; i < scrambled.size(); ++i)
        scrambled[i] = static_cast<std::uint8_t>(i * 151 + 7);
    const auto image = frame_of(scrambled);
    if (!image.empty())
        CHECK(image.pixels.size() == std::size_t{image.width} * image.height * 3);
}

TEST_CASE("read_video_frame rend une image vide quand la source lache", "[video_frame]")
{
    const auto whole = sample("video_seconds.mp4");
    const auto mdat = std::search(whole.begin(), whole.end(), std::begin("mdat"), std::end("mdat") - 1);
    REQUIRE(mdat != whole.end());

    // Dès le premier octet.
    {
        FailingSource source(whole, 0);
        CHECK(read_video_frame(source, "video", whole.size(), 0).empty());
    }
    // Une fois l'index lu, avant les images.
    {
        FailingSource source(whole, static_cast<std::uint64_t>(mdat - whole.begin()) + 8);
        CHECK(read_video_frame(source, "video", whole.size(), 0).empty());
    }
    // Une source absente.
    {
        MemorySource source;
        source.contents["video"] = whole;
        source.available = false;
        CHECK(read_video_frame(source, "video", whole.size(), 0).empty());
    }
}

TEST_CASE("read_video_frame s'arrete sur demande", "[video_frame]")
{
    MemorySource source;
    source.contents["video"] = sample("video_seconds.mp4");
    std::stop_source stop;
    stop.request_stop();
    CHECK(read_video_frame(source, "video", source.contents["video"].size(), 0, stop.get_token()).empty());
    CHECK(source.reads["video"] == 0);
}

TEST_CASE("read_video_frame lit une video au nom accentue sur disque", "[video_frame]")
{
    const TempDir dir;
    const auto bytes = sample("video_seconds.mkv");
    write_file(dir.path() / utf8_path("Été à Noël/clip_éà.mkv"),
               std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    transfertphoto::DirectorySource source(dir.path());
    const auto image = read_video_frame(source, "Été à Noël/clip_éà.mkv", bytes.size(), 0);
    CHECK(centre(image) == Colour::yellow);
}
