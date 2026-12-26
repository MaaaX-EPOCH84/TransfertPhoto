#include "core/device_reading.hpp"

#include "core/directory_source.hpp"
#include "core/duplicates.hpp"
#include "core/patient_source.hpp"
#include "core/photo_date.hpp"
#include "core/preview.hpp"
#include "core/session.hpp"
#include "exif_samples.hpp"
#include "fake_device.hpp"
#include "memory_source.hpp"
#include "raw_samples.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

using namespace transfertphoto;
using namespace test_support;

namespace {

std::string pattern(std::size_t size, unsigned seed = 7)
{
    std::string content(size, '\0');
    for (std::size_t i = 0; i < size; ++i)
        content[i] = static_cast<char>((i * seed + i / 1000) % 251);
    return content;
}

std::string text(const std::vector<std::uint8_t>& bytes)
{
    return {bytes.begin(), bytes.end()};
}

struct Phone {
    std::shared_ptr<FakeDevice> device = std::make_shared<FakeDevice>();
    FakeDeviceSource source{device, "Téléphone"};

    int opens(const std::string& path) const
    {
        const auto found = device->opens.find(path);
        return found == device->opens.end() ? 0 : found->second;
    }
    std::uint64_t bytes(const std::string& path) const
    {
        const auto found = device->bytes.find(path);
        return found == device->bytes.end() ? 0 : found->second;
    }
};

std::string read(Source& source, const std::string& path, std::uint64_t offset, std::size_t count)
{
    std::string buffer(count, '?');
    std::error_code error;
    const auto done = source.read_range(path, offset, std::as_writable_bytes(std::span(buffer)), error);
    CHECK_FALSE(error);
    buffer.resize(done);
    return buffer;
}

// Un NEF de plusieurs mégaoctets : la vignette, le capteur, le grand aperçu,
// et les répertoires à la fin, là où un appareil peut les mettre.
struct HeavyRaw {
    std::vector<std::uint8_t> small = sample_thumbnail();
    std::vector<std::uint8_t> large = jpeg_sized(1600, 1200);
    std::vector<std::uint8_t> file;

    HeavyRaw()
    {
        large.resize(300'000, 0x5A);
        TiffBuilder tiff;
        const std::string date("2023:12:25 18:04:00", 20);
        const auto small_at = tiff.block(small);
        (void)tiff.block(std::vector<std::uint8_t>(3'000'000, 0x33));
        const auto large_at = tiff.block(large);
        (void)tiff.block(std::vector<std::uint8_t>(3'000'000, 0x44));
        const auto date_at = tiff.block(std::vector<std::uint8_t>(date.begin(), date.end()));
        const auto exif = tiff.ifd({{tag_date_time_original, 2, 20, date_at}});
        const auto sub = tiff.ifd({long_entry(tag_new_subfile_type, 1), short_entry(tag_compression, 6),
                                   long_entry(tag_jpeg_offset, large_at),
                                   long_entry(tag_jpeg_length, static_cast<std::uint32_t>(large.size()))});
        const auto ifd0 = tiff.ifd({long_entry(tag_new_subfile_type, 1), short_entry(tag_compression, 6),
                                    short_entry(tag_orientation, 6), long_entry(tag_sub_ifds, sub),
                                    long_entry(tag_jpeg_offset, small_at),
                                    long_entry(tag_jpeg_length, static_cast<std::uint32_t>(small.size())),
                                    long_entry(0x8769, exif)});
        file = tiff.finish(ifd0);
    }
};

} // namespace

TEST_CASE("fichier garde : sur un appareil, ouvert une fois et lu par blocs")
{
    Phone phone;
    const auto content = pattern(3 * device_block_size + 100);
    phone.device->files["a.jpg"] = content;
    KeptFileSource kept(phone.source, "a.jpg");
    CHECK(phone.opens("a.jpg") == 0);

    // Des petites lectures en désordre, à cheval sur deux blocs comprises.
    for (const std::size_t offset : {std::size_t{0}, 2 * device_block_size - 10, std::size_t{500},
                                     3 * device_block_size - 5, device_block_size, 3 * device_block_size + 90}) {
        INFO(offset);
        CHECK(read(kept, "a.jpg", offset, 40) == content.substr(offset, 40));
    }
    CHECK(read(kept, "a.jpg", content.size(), 10).empty());
    CHECK(read(kept, "a.jpg", 10 * device_block_size, 10).empty());
    CHECK(phone.opens("a.jpg") == 1);
    CHECK(phone.bytes("a.jpg") == content.size());

    // Une grande lecture passe sans détour.
    CHECK(read(kept, "a.jpg", 0, content.size()) == content);
    CHECK(phone.opens("a.jpg") == 1);
}

TEST_CASE("fichier garde : les autres fichiers se lisent au travers")
{
    Phone phone;
    phone.device->files = {{"a.mp4", pattern(100)}, {"a.thm", pattern(200, 3)}};
    KeptFileSource kept(phone.source, "a.mp4");
    CHECK(read(kept, "a.thm", 0, 200) == phone.device->files["a.thm"]);
    CHECK(phone.opens("a.mp4") == 0);
}

TEST_CASE("fichier garde : hors d'un appareil, chaque lecture est celle qu'on demande")
{
    MemorySource source;
    source.contents["a.jpg"] = std::vector<std::uint8_t>(200'000, 1);
    KeptFileSource kept(source, "a.jpg");
    kept.keep_whole(200'000);
    CHECK(source.bytes_read == 0);
    CHECK(read(kept, "a.jpg", 100, 8).size() == 8);
    CHECK(source.bytes_read == 8);
}

TEST_CASE("fichier garde : lu en entier d'un coup, il ne se relit plus")
{
    Phone phone;
    const auto content = pattern(200'000);
    phone.device->files["a.png"] = content;
    {
        KeptFileSource kept(phone.source, "a.png");
        kept.keep_whole(content.size());
        CHECK(read(kept, "a.png", 0, content.size()) == content);
        CHECK(read(kept, "a.png", 150'000, 10) == content.substr(150'000, 10));
        CHECK(read(kept, "a.png", content.size(), 10).empty());
        CHECK(phone.opens("a.png") == 1);
        CHECK(phone.bytes("a.png") == content.size());
    }
    // Plus gros qu'annoncé : pas gardé, et sa fin se lit.
    KeptFileSource kept(phone.source, "a.png");
    kept.keep_whole(content.size() - 1000);
    CHECK(read(kept, "a.png", content.size() - 10, 20) == content.substr(content.size() - 10));
}

TEST_CASE("fichier garde : une erreur se rend, et la lecture suivante reessaie")
{
    Phone phone;
    phone.device->files["a.jpg"] = pattern(1000);
    KeptFileSource kept(phone.source, "a.jpg");
    phone.device->plugged = false;
    std::byte byte{};
    std::error_code error;
    CHECK(kept.read_range("a.jpg", 0, std::span(&byte, 1), error) == 0);
    CHECK(error == std::errc::no_such_device);
    phone.device->plugged = true;
    CHECK(kept.read_range("a.jpg", 0, std::span(&byte, 1), error) == 1);
    CHECK_FALSE(error);
}

TEST_CASE("fichier garde et debuts gardes : une absence fait tout oublier")
{
    Phone phone;
    const auto before = pattern(3 * device_block_size, 3);
    const auto after = pattern(3 * device_block_size, 5);
    phone.device->files["a.jpg"] = before;
    std::stop_source stop;
    PatientSource patient(
        phone.source, stop.get_token(),
        [&](bool waiting) {
            if (waiting) {
                phone.device->files["a.jpg"] = after;
                phone.device->plugged = true;
            }
        },
        {std::chrono::milliseconds(1), std::chrono::milliseconds(5)});
    KeptFileSource kept(patient, "a.jpg");
    HeadCacheSource heads(patient);
    CHECK(read(kept, "a.jpg", 0, 100) == before.substr(0, 100));
    CHECK(read(heads, "a.jpg", 0, 100) == before.substr(0, 100));

    phone.device->plugged = false;
    // À cheval : le premier bloc est en mémoire, le second viendra après le
    // retour. Jamais une moitié de chaque.
    const auto position = device_block_size - 50;
    CHECK(read(kept, "a.jpg", position, 100) == after.substr(position, 100));
    CHECK(read(kept, "a.jpg", 0, 100) == after.substr(0, 100));
    CHECK(read(heads, "a.jpg", 0, 100) == after.substr(0, 100));
}

TEST_CASE("debuts gardes : signature, date et debut compare en une seule ouverture")
{
    Phone phone;
    auto photo = text(jpeg_with_capture_date("2023:12:25 18:04:00"));
    photo.append(500'000, 'Z');
    phone.device->files["a.jpg"] = photo;
    HeadCacheSource heads(phone.source);
    CHECK(read(heads, "a.jpg", 0, 512) == photo.substr(0, 512));
    CHECK(read_photo_date(heads, "a.jpg", photo.size()).date.has_value());
    CHECK(read(heads, "a.jpg", 0, duplicate_head_bytes) == photo.substr(0, duplicate_head_bytes));
    CHECK(phone.opens("a.jpg") == 1);
    CHECK(phone.bytes("a.jpg") == device_block_size);
    // Au-delà du début, l'appareil.
    CHECK(read(heads, "a.jpg", device_block_size - 5, 10) == photo.substr(device_block_size - 5, 10));
    CHECK(phone.opens("a.jpg") == 2);
}

TEST_CASE("debuts gardes : un petit fichier tient tout entier, et le volume garde est borne")
{
    Phone phone;
    phone.device->files = {{"petit.jpg", pattern(1000)}, {"a.jpg", pattern(100'000)}, {"b.jpg", pattern(100'000, 5)}};
    HeadCacheSource heads(phone.source, device_block_size + 2000);
    CHECK(read(heads, "petit.jpg", 0, 512) == phone.device->files["petit.jpg"].substr(0, 512));
    CHECK(read(heads, "petit.jpg", 900, 512).size() == 100);
    CHECK(read(heads, "petit.jpg", 1000, 1).empty());
    CHECK(phone.opens("petit.jpg") == 1);
    for (int i = 0; i < 2; ++i) {
        CHECK(read(heads, "a.jpg", 10, 10) == phone.device->files["a.jpg"].substr(10, 10));
        CHECK(read(heads, "b.jpg", 10, 10) == phone.device->files["b.jpg"].substr(10, 10));
    }
    CHECK(phone.opens("a.jpg") == 1);
    // Plus de place : lu à chaque fois, et rien de plus que demandé.
    CHECK(phone.opens("b.jpg") == 2);
    CHECK(phone.bytes("b.jpg") == 20);
}

TEST_CASE("un RAW d'un appareil donne sa date et ses apercus sans etre lu en entier")
{
    const HeavyRaw raw;
    Phone phone;
    phone.device->files["a.nef"] = text(raw.file);
    REQUIRE(raw.file.size() > 6'000'000);

    CHECK(read_photo_date(phone.source, "a.nef", raw.file.size()).date == LocalDateTime{2023, 12, 25, 18, 4, 0, 0});
    CHECK(phone.bytes("a.nef") <= 4 * device_block_size);

    phone.device->bytes.clear();
    const auto small = read_embedded_preview(phone.source, "a.nef", raw.file.size());
    CHECK(small.jpeg == raw.small);
    CHECK(small.orientation == 6);
    CHECK(phone.bytes("a.nef") <= 6 * device_block_size);

    // Le grand aperçu n'a été lu que par son début pour être mesuré : une fois
    // choisi, il doit arriver entier.
    phone.device->bytes.clear();
    const auto large = read_embedded_preview(phone.source, "a.nef", raw.file.size(), largest_preview);
    CHECK(large.jpeg == raw.large);
    CHECK(large.width == 1600);
    CHECK(phone.bytes("a.nef") <= raw.large.size() + 6 * device_block_size);
}

TEST_CASE("un RAF donne la date et la vignette de son JPEG sans le lire en entier")
{
    auto jpeg = jpeg_sized_with_tiff(1920, 1280,
                                     tiff_with_thumbnail("2023:12:25 18:04:00", sample_thumbnail(), 6));
    jpeg.resize(jpeg.size() + 1'000'000, 0x11);
    const auto raf = raf_with_preview(jpeg);
    Phone phone;
    phone.device->files["a.raf"] = text(raf);

    CHECK(read_photo_date(phone.source, "a.raf", raf.size()).date == LocalDateTime{2023, 12, 25, 18, 4, 0, 0});
    const auto small = read_embedded_preview(phone.source, "a.raf", raf.size());
    CHECK(small.jpeg == sample_thumbnail());
    CHECK(small.orientation == 6);
    CHECK(phone.bytes("a.raf") < 500'000);

    const auto large = read_embedded_preview(phone.source, "a.raf", raf.size(), largest_preview);
    CHECK(large.jpeg == jpeg);
    CHECK(large.width == 1920);
    CHECK(large.height == 1280);
    CHECK(large.orientation == 6);
}

TEST_CASE("un CR3 d'un appareil donne ses deux apercus sans etre lu en entier")
{
    // PRVW commence après le premier bloc : rien n'en est lu avant qu'on le
    // cherche.
    auto small = sample_thumbnail();
    small.resize(100'000, 0x22);
    auto large = jpeg_sized(1620, 1080);
    large.resize(300'000, 0x23);
    auto cr3 = cr3_with_previews(large, 1620, 1080, small, 160, 120, 8);
    const auto sensor = iso_box("mdat", std::vector<std::uint8_t>(3'000'000, 0x24));
    cr3.insert(cr3.end(), sensor.begin(), sensor.end());
    Phone phone;
    phone.device->files["a.cr3"] = text(cr3);

    // Exiv2 relit plusieurs fois les boîtes imbriquées : comme la fenêtre, par
    // un fichier gardé.
    {
        KeptFileSource kept(phone.source, "a.cr3");
        CHECK(read_embedded_preview(kept, "a.cr3", cr3.size()).jpeg == small);
    }
    KeptFileSource kept(phone.source, "a.cr3");
    const auto preview = read_embedded_preview(kept, "a.cr3", cr3.size(), largest_preview);
    CHECK(preview.jpeg == large);
    CHECK(preview.orientation == 8);
    CHECK(phone.opens("a.cr3") == 2);
    CHECK(phone.bytes("a.cr3") < 1'200'000);
}

TEST_CASE("l'analyse d'un telephone n'ouvre chaque photo qu'une fois")
{
    Phone phone;
    const HeavyRaw raw;
    const auto photo = [](const std::string& date, char fill) {
        auto bytes = text(jpeg_with_capture_date(date));
        bytes.append(2'000'000, fill);
        return bytes;
    };
    // a et b ont la même taille mais pas le même contenu ; c et d sont le même
    // fichier, qui se lit alors en entier : c'est la règle des doublons.
    phone.device->files = {{"DCIM/a.jpg", photo("2023:12:25 18:04:00", 'a')},
                           {"DCIM/b.jpg", photo("2023:12:26 18:04:00", 'b')},
                           {"DCIM/c.jpg", photo("2023:12:27 18:04:00", 'c') + "+"},
                           {"DCIM/d.jpg", photo("2023:12:27 18:04:00", 'c') + "+"},
                           {"DCIM/e.nef", text(raw.file)}};
    phone.device->modified = std::chrono::system_clock::now();
    TempDir library_root;
    DirectorySource library(library_root.path());
    const auto analysis = analyse(phone.source, library, library_root.path(), {2030, 1, 1, 0, 0, 0, 0}, {});
    REQUIRE(analysis.outcome == ScanOutcome::completed);
    REQUIRE(analysis.source_dating.media.size() == 5);
    for (const auto& dates : analysis.source_dating.media)
        CHECK(dates.retained().origin == DateOrigin::metadata);
    REQUIRE(analysis.duplicates.groups.size() == 1);

    for (const std::string path : {"DCIM/a.jpg", "DCIM/b.jpg"}) {
        CHECK(phone.opens(path) == 1);
        CHECK(phone.bytes(path) == device_block_size);
    }
    for (const std::string path : {"DCIM/c.jpg", "DCIM/d.jpg"}) {
        CHECK(phone.opens(path) == 2);
        CHECK(phone.bytes(path) == phone.device->files[path].size() + device_block_size);
    }
    CHECK(phone.opens("DCIM/e.nef") == 2);
    CHECK(phone.bytes("DCIM/e.nef") <= 5 * device_block_size);
}
