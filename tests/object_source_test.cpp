#include "core/object_source.hpp"

#include "core/deleter.hpp"
#include "core/inventory.hpp"
#include "core/patient_source.hpp"
#include "core/safe_copy.hpp"
#include "fake_deleter.hpp"
#include "fake_objects.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace transfertphoto;
using test_support::FakeDeleter;
using test_support::FakeObject;
using test_support::FakeObjectConnector;
using test_support::FakeObjectDevice;
using test_support::TempDir;

namespace {

const std::string jpeg = "\xFF\xD8\xFF\xE0 une photo";

struct Phone {
    std::shared_ptr<FakeObjectDevice> device = std::make_shared<FakeObjectDevice>();
    std::unique_ptr<Source> source =
        std::make_unique<ObjectSource>(std::make_unique<FakeObjectConnector>(device), "Pixel de Zoé");
};

// Un téléphone ordinaire : une mémoire, des photos dans DCIM/Camera, et autre
// chose ailleurs.
struct Pixel : Phone {
    std::size_t storage = device->folder(0, "Mémoire interne");
    std::size_t music = device->folder(storage, "Music");
    std::size_t song = device->file(music, "chanson.mp3", "la la");
    std::size_t dcim = device->folder(storage, "DCIM");
    std::size_t camera = device->folder(dcim, "Camera");
    std::size_t first = device->file(camera, "IMG_0001.JPG", jpeg);
    std::size_t second = device->file(camera, "IMG_0002.JPG", jpeg + " de plus");
};

const std::string first_path = "Mémoire interne/DCIM/Camera/IMG_0001.JPG";
const std::string second_path = "Mémoire interne/DCIM/Camera/IMG_0002.JPG";

std::vector<std::string> paths(Source& source, ScanOutcome expected = ScanOutcome::completed)
{
    std::vector<std::string> found;
    const auto result = source.scan([&](const SourceEntry& entry) { found.push_back(entry.relative_path); }, {});
    CHECK(result.outcome == expected);
    std::ranges::sort(found);
    return found;
}

std::string text(std::span<const std::byte> bytes)
{
    std::string result;
    for (const auto byte : bytes)
        result.push_back(static_cast<char>(byte));
    return result;
}

std::string read_all(Source& source, const std::string& path, std::error_code& error)
{
    std::array<std::byte, 64> buffer{};
    const auto count = source.read_range(path, 0, buffer, error);
    return text(std::span(buffer).first(count));
}

} // namespace

TEST_CASE("un appareil a objets ne donne que ses dossiers DCIM")
{
    Pixel phone;
    CHECK(phone.source->is_available());
    CHECK(phone.source->is_device());
    CHECK_FALSE(phone.source->has_trash());
    CHECK_FALSE(phone.source->local_path(first_path));
    CHECK(phone.source->display_name() == "Pixel de Zoé");
    CHECK(paths(*phone.source) == std::vector{first_path, second_path});
    CHECK(phone.device->sessions == 1);
}

TEST_CASE("un fichier d'un appareil a objets garde sa taille et sa date")
{
    Pixel phone;
    std::vector<SourceEntry> entries;
    const auto result = phone.source->scan([&](const SourceEntry& entry) { entries.push_back(entry); }, {});
    CHECK(result.errors.empty());
    REQUIRE(entries.size() == 2);
    const auto& entry = entries.front().relative_path == first_path ? entries.front() : entries.back();
    CHECK(entry.size == jpeg.size());
    CHECK(entry.modified == phone.device->modified);
    CHECK_FALSE(entry.hidden);
}

TEST_CASE("DCIM se trouve dans chaque memoire et sans regarder la casse")
{
    Pixel phone;
    const auto card = phone.device->folder(0, "Carte SD");
    phone.device->file(phone.device->folder(card, "dcim"), "P1.JPG", jpeg);
    CHECK(paths(*phone.source) == std::vector<std::string>{"Carte SD/dcim/P1.JPG", first_path, second_path});
}

TEST_CASE("sans DCIM un appareil a objets donne tout")
{
    Phone phone;
    const auto storage = phone.device->folder(0, "Internal Storage");
    phone.device->file(phone.device->folder(storage, "202312__"), "IMG_1.HEIC", "x");
    phone.device->file(storage, "racine.jpg", "y");
    CHECK(paths(*phone.source)
          == std::vector<std::string>{"Internal Storage/202312__/IMG_1.HEIC", "Internal Storage/racine.jpg"});
}

TEST_CASE("un telephone verrouille est un appareil absent")
{
    SECTION("ses memoires sont vides")
    {
        Pixel phone;
        phone.device->locked = true;
        CHECK_FALSE(phone.source->is_available());
        CHECK(paths(*phone.source, ScanOutcome::source_unavailable).empty());
        // Déverrouillé, il est vu aussitôt.
        phone.device->locked = false;
        CHECK(phone.source->is_available());
        CHECK(paths(*phone.source).size() == 2);
    }
    SECTION("il ne montre aucune memoire")
    {
        Phone phone;
        CHECK_FALSE(phone.source->is_available());
        CHECK(paths(*phone.source, ScanOutcome::source_unavailable).empty());
    }
}

TEST_CASE("un appareil qui dresse sa liste se dit absent, et en preparation")
{
    Pixel phone;
    phone.device->preparing = true;
    CHECK_FALSE(phone.source->is_available());
    CHECK(phone.source->is_preparing());
    phone.device->preparing = false;
    CHECK(phone.source->is_available());
    CHECK_FALSE(phone.source->is_preparing());
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("un appareil absent ne coute aucune question")
{
    Pixel phone;
    phone.device->unplug();
    CHECK_FALSE(phone.source->is_available());
    std::error_code error;
    (void)read_all(*phone.source, first_path, error);
    CHECK(error == std::errc::no_such_device);
    CHECK(phone.source->remove_permanently(first_path) == std::errc::no_such_device);
    CHECK(phone.device->questions == 0);
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("une fois debranche, un appareil n'est plus interroge")
{
    Pixel phone;
    CHECK(phone.source->is_available());
    const auto asked = phone.device->questions;
    phone.device->unplug();
    CHECK_FALSE(phone.source->is_available());
    CHECK(phone.device->questions == asked);
}

TEST_CASE("ce qui est cache le reste sous un dossier cache")
{
    Pixel phone;
    const auto secret = phone.device->folder(phone.dcim, "secret");
    phone.device->objects[secret]->hidden = true;
    phone.device->file(phone.device->folder(secret, "dedans"), "S.JPG", jpeg);
    phone.device->objects[phone.first]->hidden = true;

    std::vector<std::string> hidden;
    (void)phone.source->scan(
        [&](const SourceEntry& entry) {
            if (entry.hidden)
                hidden.push_back(entry.relative_path);
        },
        {});
    std::ranges::sort(hidden);
    CHECK(hidden == std::vector<std::string>{first_path, "Mémoire interne/DCIM/secret/dedans/S.JPG"});
}

TEST_CASE("les noms en double ou refuses par Windows sont retouches")
{
    Phone phone;
    const auto storage = phone.device->folder(0, "SD");
    const auto other = phone.device->folder(0, "SD");
    const auto dcim = phone.device->folder(storage, "DCIM");
    phone.device->file(dcim, "IMG.JPG", "un");
    phone.device->file(dcim, "IMG.JPG", "deux");
    phone.device->file(dcim, "IMG.JPG", "trois");
    phone.device->file(dcim, "12:30/a?.jpg", "heure");
    phone.device->file(dcim, "fin. ", "point");
    phone.device->file(phone.device->folder(other, "DCIM"), "IMG.JPG", "carte");

    CHECK(paths(*phone.source)
          == std::vector<std::string>{"SD (2)/DCIM/IMG.JPG", "SD/DCIM/12_30_a_.jpg", "SD/DCIM/IMG (2).JPG",
                                      "SD/DCIM/IMG (3).JPG", "SD/DCIM/IMG.JPG", "SD/DCIM/fin._"});

    std::error_code error;
    CHECK(read_all(*phone.source, "SD/DCIM/IMG.JPG", error) == "un");
    CHECK(read_all(*phone.source, "SD/DCIM/IMG (2).JPG", error) == "deux");
    CHECK(read_all(*phone.source, "SD/DCIM/IMG (3).JPG", error) == "trois");
    CHECK(read_all(*phone.source, "SD/DCIM/12_30_a_.jpg", error) == "heure");
    CHECK(read_all(*phone.source, "SD (2)/DCIM/IMG.JPG", error) == "carte");
    CHECK_FALSE(error);

    // Et la suppression vise le bon.
    CHECK_FALSE(phone.source->remove_permanently("SD/DCIM/IMG (2).JPG"));
    CHECK(phone.device->deleted.size() == 1);
    CHECK(read_all(*phone.source, "SD/DCIM/IMG.JPG", error) == "un");
    CHECK(read_all(*phone.source, "SD/DCIM/IMG (3).JPG", error) == "trois");
    (void)read_all(*phone.source, "SD/DCIM/IMG (2).JPG", error);
    CHECK(error == std::errc::no_such_file_or_directory);
}

TEST_CASE("un dossier illisible ou un fichier sans taille n'arretent pas le parcours")
{
    Pixel phone;
    const auto broken = phone.device->folder(phone.dcim, "abime");
    phone.device->objects[broken]->failure = std::make_error_code(std::errc::permission_denied);
    FakeObject vague;
    vague.name = "vague.jpg";
    vague.sized = false;
    phone.device->add(phone.camera, vague);

    std::vector<std::string> found;
    const auto result =
        phone.source->scan([&](const SourceEntry& entry) { found.push_back(entry.relative_path); }, {});
    CHECK(result.outcome == ScanOutcome::completed);
    CHECK(found.size() == 2);
    REQUIRE(result.errors.size() == 2);
    const auto error_of = [&](const std::string& path) {
        const auto error = std::ranges::find(result.errors, path, &SourceError::relative_path);
        return error == result.errors.end() ? std::error_code() : error->error;
    };
    CHECK(error_of("Mémoire interne/DCIM/abime") == std::errc::permission_denied);
    CHECK(error_of("Mémoire interne/DCIM/Camera/vague.jpg") == std::errc::io_error);
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("le parcours d'un appareil a objets s'arrete a la demande")
{
    Pixel phone;
    for (int i = 0; i < 50; ++i)
        phone.device->file(phone.camera, "V" + std::to_string(i) + ".JPG", jpeg);
    std::stop_source stop;
    std::size_t seen = 0;
    const auto result = phone.source->scan(
        [&](const SourceEntry&) {
            if (++seen == 3)
                stop.request_stop();
        },
        stop.get_token());
    CHECK(result.outcome == ScanOutcome::interrupted);
    CHECK(seen == 3);

    // Le dossier n'a pas été lu jusqu'au bout : la suite se trouve quand même.
    std::error_code error;
    CHECK(read_all(*phone.source, "Mémoire interne/DCIM/Camera/V49.JPG", error) == jpeg);
    CHECK_FALSE(error);
}

TEST_CASE("un appareil a objets debranche pendant le parcours est perdu")
{
    Pixel phone;
    SECTION("au milieu d'un dossier")
    {
        phone.device->on_child = [&](const std::string& path) {
            if (path == second_path)
                phone.device->unplug();
        };
    }
    SECTION("apres le dernier fichier")
    {
        const auto result = phone.source->scan(
            [&](const SourceEntry& entry) {
                if (entry.relative_path == second_path)
                    phone.device->unplug();
            },
            {});
        CHECK(result.outcome == ScanOutcome::source_unavailable);
        return;
    }
    const auto result = phone.source->scan([](const SourceEntry&) {}, {});
    CHECK(result.outcome == ScanOutcome::source_unavailable);
    CHECK(result.errors.empty());
}

TEST_CASE("un fichier d'un appareil a objets se lit par morceaux")
{
    Pixel phone;
    phone.device->objects[phone.first]->content = "0123456789";
    const auto file = phone.source->open_file(first_path);
    std::array<std::byte, 4> buffer{};
    std::error_code error;
    CHECK(file->read(3, buffer, error) == 4);
    CHECK(text(buffer) == "3456");
    CHECK(file->read(8, buffer, error) == 2);
    CHECK(file->read(10, buffer, error) == 0);
    CHECK(file->read(50, buffer, error) == 0);
    CHECK_FALSE(error);

    (void)read_all(*phone.source, "Mémoire interne/DCIM/Camera/absent.jpg", error);
    CHECK(error == std::errc::no_such_file_or_directory);
    (void)read_all(*phone.source, "Mémoire interne/DCIM", error);
    CHECK(error == std::errc::is_a_directory);
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("un chemin se retrouve apres un rebranchement malgre d'autres identifiants")
{
    Pixel phone;
    CHECK(paths(*phone.source).size() == 2);
    phone.device->unplug();
    CHECK_FALSE(phone.source->is_available());
    phone.device->plug();
    std::error_code error;
    CHECK(read_all(*phone.source, second_path, error) == jpeg + " de plus");
    CHECK(read_all(*phone.source, first_path, error) == jpeg);
    CHECK_FALSE(error);
    CHECK(phone.source->return_count() == 1);
}

TEST_CASE("un fichier ouvert avant un debranchement ne se lit plus apres")
{
    Pixel phone;
    const auto file = phone.source->open_file(first_path);
    std::array<std::byte, 4> buffer{};
    std::error_code error;
    CHECK(file->read(0, buffer, error) == 4);

    // Débranché et rebranché sans que personne ne lise entre-temps.
    phone.device->unplug();
    phone.device->plug();
    SECTION("il est le premier a s'en apercevoir")
    {
        CHECK(file->read(4, buffer, error) == 0);
        CHECK(error == std::errc::no_such_device);
    }
    SECTION("un autre s'en est deja apercu")
    {
        CHECK(phone.source->is_available());
        CHECK(phone.source->return_count() == 1);
    }
    CHECK(file->read(4, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
    CHECK(read_all(*phone.source, first_path, error) == jpeg);
}

TEST_CASE("un fichier ouvert avant un verrouillage ne se lit plus apres")
{
    // Sans débranchement, l'ancienne connexion répondrait encore ; mais la
    // carte a pu changer.
    Pixel phone;
    const auto file = phone.source->open_file(first_path);
    std::array<std::byte, 4> buffer{};
    std::error_code error;
    CHECK(file->read(0, buffer, error) == 4);
    phone.device->locked = true;
    CHECK_FALSE(phone.source->is_available());
    phone.device->locked = false;
    CHECK(phone.source->is_available());
    CHECK(phone.source->return_count() > 0);
    CHECK(file->read(4, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
}

TEST_CASE("une panne d'un seul fichier n'est pas un debranchement")
{
    Pixel phone;
    phone.device->objects[phone.first]->failure = std::make_error_code(std::errc::io_error);
    std::error_code error;
    (void)read_all(*phone.source, first_path, error);
    CHECK(error == std::errc::io_error);
    CHECK(read_all(*phone.source, second_path, error) == jpeg + " de plus");
    CHECK_FALSE(error);
    CHECK(phone.device->sessions == 1);
}

TEST_CASE("un appareil a objets supprime lui-meme")
{
    Pixel phone;
    FakeDeleter deleter;
    std::error_code error;
    CHECK(delete_from_source(deleter, *phone.source, first_path, false, error) == DeletionOutcome::no_trash);
    CHECK(phone.device->deleted.empty());
    CHECK(delete_from_source(deleter, *phone.source, first_path, true, error) == DeletionOutcome::deleted);
    CHECK(phone.device->deleted == std::vector{first_path});
    CHECK(paths(*phone.source) == std::vector{second_path});
    CHECK(phone.source->remove_permanently(first_path) == std::errc::no_such_file_or_directory);

    phone.device->can_delete = false;
    CHECK(delete_from_source(deleter, *phone.source, second_path, true, error) == DeletionOutcome::unsupported);
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("rien ne se supprime sur un appareil tout juste revenu")
{
    Pixel phone;
    CHECK(paths(*phone.source).size() == 2);
    phone.device->unplug();
    phone.device->plug();
    // La connexion d'avant échoue, puis la nouvelle s'ouvre : deux refus.
    CHECK(phone.source->remove_permanently(first_path) == std::errc::no_such_device);
    CHECK(phone.source->remove_permanently(first_path) == std::errc::no_such_device);
    CHECK(phone.source->return_count() == 1);
    CHECK(phone.device->deleted.empty());
    // L'appelant a pu revérifier : la suite est permise.
    CHECK_FALSE(phone.source->remove_permanently(first_path));
    CHECK(phone.device->deleted == std::vector{first_path});
}

TEST_CASE("un identifiant qui designe un autre fichier ne supprime rien")
{
    Pixel phone;
    CHECK(paths(*phone.source).size() == 2);
    // La carte a été changée sans que l'appareil photo soit débranché.
    SECTION("un autre nom")
    {
        phone.device->objects[phone.first]->name = "IMG_0777.JPG";
    }
    SECTION("une autre taille")
    {
        phone.device->objects[phone.first]->content = "plus court";
    }
    CHECK(phone.source->remove_permanently(first_path) == std::errc::no_such_device);
    CHECK(phone.device->deleted.empty());
}

TEST_CASE("une copie reprend quand l'appareil a objets revient")
{
    Pixel phone;
    const std::string large(3 * 1024 * 1024 + 7, 'z');
    phone.device->objects[phone.first]->content = large;
    int reads = 0;
    phone.device->on_read = [&](const std::string&) {
        if (++reads == 2)
            phone.device->unplug();
    };
    std::stop_source stop;
    PatientSource patient(
        *phone.source, stop.get_token(),
        [&](bool waiting) {
            if (waiting)
                phone.device->plug();
        },
        {1ms, 5ms});

    TempDir folder;
    CopyRequest request{patient, first_path, large.size(), phone.device->modified, folder.path(), "copie.jpg", true};
    auto result = copy_safely(request, stop.get_token(), {});
    CHECK(result.outcome == CopyResult::Outcome::source_returned);
    CHECK(patient.return_count() > 0);
    result = copy_safely(request, stop.get_token(), {});
    CHECK(result.outcome == CopyResult::Outcome::copied);
    std::ifstream copy(folder.path() / "copie.jpg", std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(copy), {}) == large);
}

TEST_CASE("un retour vu par un autre fil compte aussi pour celui qui attend")
{
    Pixel phone;
    PatientSource patient(*phone.source, {}, {}, {1ms, 5ms});
    CHECK(patient.is_available());
    CHECK(patient.return_count() == 0);
    phone.device->unplug();
    phone.device->plug();
    CHECK(phone.source->is_available());
    CHECK(patient.return_count() == 1);
}

TEST_CASE("l'inventaire d'un appareil a objets")
{
    Pixel phone;
    phone.device->file(phone.camera, "IMG_0001.xmp", "<x/>");
    const auto inventory = take_inventory(*phone.source, {});
    REQUIRE(inventory.media.size() == 2);
    CHECK(inventory.media[0].entry.relative_path == first_path);
    CHECK(inventory.media[0].companions.size() == 1);
    CHECK(inventory.anomaly_count() == 0);
}
