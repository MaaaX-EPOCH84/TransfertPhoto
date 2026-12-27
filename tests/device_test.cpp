#include "core/device.hpp"

#include "core/cleanup.hpp"
#include "core/deleter.hpp"
#include "core/directory_source.hpp"
#include "core/inventory.hpp"
#include "core/transfer.hpp"
#include "fake_deleter.hpp"
#include "fake_device.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::FakeCatalog;
using test_support::FakeDeleter;
using test_support::FakeDevice;
using test_support::TempDir;
using test_support::write_file;

namespace {

const std::string jpeg = "\xFF\xD8\xFF\xE0 une photo";

std::shared_ptr<FakeDevice> phone()
{
    auto device = std::make_shared<FakeDevice>();
    device->info = {"serie-1", "Pixel de Zoé"};
    device->files = {{"DCIM/IMG_0001.JPG", jpeg}, {"DCIM/IMG_0001.xmp", "<x/>"}, {"DCIM/IMG_0002.JPG", jpeg + "2"}};
    return device;
}

// Un déplacement du téléphone vers un dossier vide, toutes les photos avec
// leurs accompagnants, à plat.
struct Move {
    std::shared_ptr<FakeDevice> device = phone();
    FakeCatalog catalog;
    std::unique_ptr<Source> source;
    TempDir library_root;
    DirectorySource library{library_root.path()};
    Inventory inventory;
    TransferPlan plan;
    TransferOptions options;
    FakeDeleter deleter;

    Move()
    {
        catalog.devices = {device};
        source = catalog.open(device->info);
        inventory = take_inventory(*source, {});
        options.mode = TransferMode::move;
        for (std::size_t i = 0; i < inventory.media.size(); ++i) {
            const auto& path = inventory.media[i].entry.relative_path;
            FileOperation operation;
            operation.media_index = i;
            operation.name = path.substr(path.rfind('/') + 1);
            for (const auto& companion : inventory.media[i].companions)
                operation.companion_names.push_back(companion.entry.relative_path.substr(5));
            plan.operations.push_back(operation);
        }
    }

    TransferReport run(bool confirmed)
    {
        return run_transfer({*source, inventory, library, Inventory{}, library_root.path(), plan, options, deleter,
                             confirmed},
                            {});
    }
};

} // namespace

TEST_CASE("le catalogue ne montre que les appareils branches, dans l'ordre des noms")
{
    FakeCatalog catalog;
    for (const auto* name : {"Pixel", "EOS", "iPhone"}) {
        auto device = std::make_shared<FakeDevice>();
        device->info = {std::string("id-") + name, name};
        catalog.devices.push_back(device);
    }
    catalog.devices[2]->plugged = false;
    CHECK(catalog.connected() == std::vector<DeviceInfo>{{"id-EOS", "EOS"}, {"id-Pixel", "Pixel"}});
}

TEST_CASE("un appareil memorise s'ouvre absent, et la meme source sert a son retour")
{
    FakeCatalog catalog;
    const auto device = phone();
    device->plugged = false;
    catalog.devices = {device};

    // Le nom a changé depuis : c'est l'identité qui le reconnaît.
    const auto source = catalog.open({"serie-1", "Ancien nom"});
    REQUIRE(source);
    CHECK(source->display_name() == "Ancien nom");
    CHECK_FALSE(source->is_available());
    CHECK(take_inventory(*source, {}).outcome == ScanOutcome::source_unavailable);

    device->plugged = true;
    CHECK(source->is_available());
    CHECK(take_inventory(*source, {}).media.size() == 2);

    const auto unknown = catalog.open({"jamais-vu", "Inconnu"});
    REQUIRE(unknown);
    CHECK_FALSE(unknown->is_available());
}

TEST_CASE("un appareil n'a ni corbeille ni chemin local")
{
    FakeCatalog catalog;
    catalog.devices = {phone()};
    const auto source = catalog.open({"serie-1", ""});
    CHECK_FALSE(source->has_trash());
    CHECK_FALSE(source->local_path("DCIM/IMG_0001.JPG"));
}

TEST_CASE("sans confirmation, rien n'est supprime de l'appareil")
{
    Move move;
    const auto report = move.run(false);
    REQUIRE(report.files.size() == 2);
    CHECK(report.failures().empty());
    for (const auto& file : report.files) {
        CHECK(file.media.verified);
        CHECK(file.media.source_deletion == DeletionOutcome::no_trash);
    }
    CHECK(move.device->deleted.empty());
    CHECK(move.device->files.size() == 3);
}

TEST_CASE("confirme, le deplacement demande a l'appareil de supprimer, accompagnants compris")
{
    Move move;
    const auto report = move.run(true);
    REQUIRE(report.files.size() == 2);
    REQUIRE(report.files[0].companions.size() == 1);
    CHECK(report.files[0].media.source_deletion == DeletionOutcome::deleted);
    CHECK(report.files[0].companions[0].source_deletion == DeletionOutcome::deleted);
    CHECK(report.files[1].media.source_deletion == DeletionOutcome::deleted);
    CHECK(move.device->files.empty());
    CHECK(fs::exists(move.library_root.path() / "IMG_0001.xmp"));
    CHECK(move.deleter.trashed.empty());
    CHECK(move.deleter.removed.empty());
}

TEST_CASE("un appareil qui ne permet pas de supprimer garde ses fichiers, copies quand meme")
{
    Move move;
    move.device->can_delete = false;
    const auto report = move.run(true);
    REQUIRE(report.files.size() == 2);
    CHECK(report.failures().empty());
    CHECK(report.files[0].media.source_deletion == DeletionOutcome::unsupported);
    CHECK_FALSE(report.files[0].media.deletion_error);
    CHECK(move.device->files.size() == 3);
    CHECK(fs::exists(move.library_root.path() / "IMG_0002.JPG"));
}

TEST_CASE("une suppression refusee par l'appareil se dit avec sa cause")
{
    Move move;
    move.device->deletion_failure = std::make_error_code(std::errc::permission_denied);
    const auto report = move.run(true);
    REQUIRE(report.files.size() == 2);
    CHECK(report.files[0].media.source_deletion == DeletionOutcome::failed);
    CHECK(report.files[0].media.deletion_error == std::errc::permission_denied);
    CHECK(move.device->files.size() == 3);
}

TEST_CASE("les photos ecartees d'une serie quittent l'appareil si c'est confirme")
{
    for (const bool confirmed : {false, true}) {
        Move move;
        // IMG_0001 et son accompagnant écartés, IMG_0002 gardée.
        move.plan.operations.erase(move.plan.operations.begin());
        SeriesTrim trim;
        trim.number = 1;
        trim.kept = {1};
        trim.set_aside = {0};
        move.plan.series = {trim};
        move.options.trash_set_aside = true;
        const auto report = move.run(confirmed);
        REQUIRE(report.set_aside.size() == 2);
        CHECK(report.set_aside[0].deletion == (confirmed ? DeletionOutcome::deleted : DeletionOutcome::no_trash));
        CHECK(move.device->files.size() == (confirmed ? 0u : 3u));
    }
}

TEST_CASE("le menage demande a l'appareil de supprimer un doublon, compare d'abord")
{
    const auto device = phone();
    device->files = {{"a.jpg", jpeg}, {"b.jpg", jpeg}, {"c.jpg", jpeg + "x"}};
    FakeCatalog catalog;
    catalog.devices = {device};
    const auto source = catalog.open(device->info);
    const auto inventory = take_inventory(*source, {});
    REQUIRE(inventory.media.size() == 3);
    DuplicatePlan plan;
    plan.deletions = {{{Side::source, 1}, {Side::source, 0}}, {{Side::source, 2}, {Side::source, 0}}};
    FakeDeleter deleter;
    const auto report = clean_duplicates(*source, inventory, *source, Inventory{}, plan, deleter, true, {});
    REQUIRE(report.entries.size() == 2);
    CHECK(report.entries[0].deletion == DeletionOutcome::deleted);
    CHECK(report.entries[1].outcome == CleanupEntry::Outcome::not_identical);
    CHECK(device->deleted == std::vector<std::string>{"b.jpg"});
}

TEST_CASE("un dossier local passe par le deleter, meme confirme")
{
    TempDir root;
    write_file(root.path() / "a.jpg", jpeg);
    DirectorySource source(root.path());
    FakeDeleter deleter;
    std::error_code error;
    CHECK(delete_from_source(deleter, source, "a.jpg", true, error) == DeletionOutcome::trashed);
    CHECK(deleter.trashed == std::vector<fs::path>{root.path() / "a.jpg"});
    CHECK(source.has_trash() == volume_has_trash(root.path()));
}

TEST_CASE("un dossier local supprime pour de bon quand on le lui demande")
{
    TempDir root;
    write_file(root.path() / "a.jpg", jpeg);
    DirectorySource source(root.path());
    CHECK_FALSE(source.remove_permanently("a.jpg"));
    CHECK_FALSE(fs::exists(root.path() / "a.jpg"));
    CHECK(source.remove_permanently("a.jpg"));
}

TEST_CASE("les trois systemes ont un catalogue d'appareils")
{
    CHECK(system_device_catalog() != nullptr);
}

TEST_CASE("deux appareils du meme nom se distinguent dans la liste")
{
    CHECK(devices_to_show({}).empty());
    // Par la fin du numéro de série, ou de l'identité ; un appareil vu deux
    // fois ne compte qu'une.
    const std::vector<ConnectedDevice> found{{{"b", "iPhone"}, "SERIE1234"},
                                             {{"c-5678", "iPhone"}, ""},
                                             {{"a", "Pixel"}, "XYZ"},
                                             {{"a", "Pixel"}, "XYZ"}};
    CHECK(devices_to_show(found)
          == std::vector<DeviceInfo>{{"a", "Pixel"}, {"b", "iPhone (…1234)"}, {"c-5678", "iPhone (…5678)"}});
    // Une série plus courte que ce qu'on en montre.
    CHECK(devices_to_show({{{"a", "Pixel"}, "7"}, {{"b", "Pixel"}, "8"}})
          == std::vector<DeviceInfo>{{"a", "Pixel (…7)"}, {"b", "Pixel (…8)"}});
}
