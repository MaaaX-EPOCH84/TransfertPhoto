#include "core/cleanup.hpp"

#include "core/directory_source.hpp"
#include "core/inventory.hpp"
#include "fake_deleter.hpp"
#include "memory_source.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stop_token>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::FakeDeleter;
using test_support::TempDir;
using test_support::write_file;

namespace {

const std::string jpeg = std::string("\xFF\xD8\xFF\xE0", 4) + "JFIF" + std::string(5000, 'p');

// Une carte et une bibliothèque sur disque, inventoriées.
struct Fixture {
    TempDir card_root;
    TempDir library_root;
    DirectorySource card{card_root.path()};
    DirectorySource library{library_root.path()};
    Inventory card_inventory;
    Inventory library_inventory;
    FakeDeleter deleter;

    void inventory()
    {
        card_inventory = take_inventory(card, {});
        library_inventory = take_inventory(library, {});
    }

    FileRef ref(Side side, const std::string& path) const
    {
        const auto& media = (side == Side::source ? card_inventory : library_inventory).media;
        const auto found = std::ranges::find(media, path, [](const MediaItem& m) { return m.entry.relative_path; });
        REQUIRE(found != media.end());
        return {side, static_cast<std::size_t>(found - media.begin())};
    }

    CleanupReport clean(const DuplicatePlan& plan, bool confirmed = false, std::stop_token stop = {})
    {
        return clean_duplicates(card, card_inventory, library, library_inventory, plan, deleter, confirmed, stop);
    }
};

using enum Side;

} // namespace

TEST_CASE("une copie identique part a la corbeille avec son accompagnant jumeau")
{
    Fixture f;
    write_file(f.library_root.path() / "2023" / "12" / "25" / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "2023" / "12" / "25" / "IMG_0001.xmp", "<x/>");
    write_file(f.library_root.path() / "Divers" / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "Divers" / "IMG_0001.xmp", "<x/>");
    f.inventory();
    const auto kept = f.ref(destination, "2023/12/25/IMG_0001.JPG");
    const auto doomed = f.ref(destination, "Divers/IMG_0001.JPG");

    DuplicatePlan plan;
    plan.deletions = {{doomed, kept}};
    plan.companion_deletions = {{{doomed, 0}, {kept, 0}}};
    const auto report = f.clean(plan);

    REQUIRE(report.entries.size() == 2);
    CHECK(report.entries[0].outcome == CleanupEntry::Outcome::removed);
    CHECK(report.entries[0].deletion == DeletionOutcome::trashed);
    CHECK(report.entries[1].companion == std::size_t{0});
    CHECK(report.entries[1].deletion == DeletionOutcome::trashed);
    CHECK(report.removed_media() == std::vector<FileRef>{doomed});
    CHECK_FALSE(fs::exists(f.library_root.path() / "Divers" / "IMG_0001.JPG"));
    CHECK_FALSE(fs::exists(f.library_root.path() / "Divers" / "IMG_0001.xmp"));
    CHECK(fs::exists(f.library_root.path() / "2023" / "12" / "25" / "IMG_0001.JPG"));
    CHECK(fs::exists(f.library_root.path() / "2023" / "12" / "25" / "IMG_0001.xmp"));
}

TEST_CASE("une copie qui a change depuis la recherche est gardee, ses accompagnants aussi")
{
    Fixture f;
    write_file(f.card_root.path() / "DCIM" / "IMG_0001.JPG", jpeg);
    write_file(f.card_root.path() / "DCIM" / "IMG_0001.xmp", "<x/>");
    write_file(f.library_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "IMG_0001.xmp", "<x/>");
    f.inventory();
    const auto doomed = f.ref(source, "DCIM/IMG_0001.JPG");
    const auto kept = f.ref(destination, "IMG_0001.JPG");
    // Retouchée entre la recherche et le ménage, à la même taille.
    auto changed = jpeg;
    changed.back() = 'q';
    write_file(f.library_root.path() / "IMG_0001.JPG", changed);

    DuplicatePlan plan;
    plan.deletions = {{doomed, kept}};
    plan.companion_deletions = {{{doomed, 0}, {kept, 0}}};
    const auto report = f.clean(plan);

    REQUIRE(report.entries.size() == 2);
    CHECK(report.entries[0].outcome == CleanupEntry::Outcome::not_identical);
    CHECK(report.entries[1].outcome == CleanupEntry::Outcome::carrier_kept);
    CHECK(report.removed_media().empty());
    CHECK(f.deleter.trashed.empty());
    CHECK(fs::exists(f.card_root.path() / "DCIM" / "IMG_0001.xmp"));
}

TEST_CASE("un accompagnant different de son jumeau reste")
{
    Fixture f;
    write_file(f.card_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.card_root.path() / "IMG_0001.xmp", "<retouches de la carte/>");
    write_file(f.library_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "IMG_0001.xmp", "<x/>");
    f.inventory();
    const auto doomed = f.ref(source, "IMG_0001.JPG");
    const auto kept = f.ref(destination, "IMG_0001.JPG");

    DuplicatePlan plan;
    plan.deletions = {{doomed, kept}};
    plan.companion_deletions = {{{doomed, 0}, {kept, 0}}};
    const auto report = f.clean(plan);

    REQUIRE(report.entries.size() == 2);
    CHECK(report.entries[0].deletion == DeletionOutcome::trashed);
    CHECK(report.entries[1].outcome == CleanupEntry::Outcome::not_identical);
    CHECK(fs::exists(f.card_root.path() / "IMG_0001.xmp"));
}

TEST_CASE("sans corbeille, rien ne part sans la double confirmation")
{
    Fixture f;
    write_file(f.card_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "IMG_0001.JPG", jpeg);
    f.inventory();
    f.deleter.trash_available = false;
    DuplicatePlan plan;
    plan.deletions = {{f.ref(source, "IMG_0001.JPG"), f.ref(destination, "IMG_0001.JPG")}};

    const auto unconfirmed = f.clean(plan, false);
    REQUIRE(unconfirmed.entries.size() == 1);
    CHECK(unconfirmed.entries[0].deletion == DeletionOutcome::no_trash);
    CHECK(fs::exists(f.card_root.path() / "IMG_0001.JPG"));
    CHECK(unconfirmed.removed_media().empty());

    const auto confirmed = f.clean(plan, true);
    REQUIRE(confirmed.entries.size() == 1);
    CHECK(confirmed.entries[0].deletion == DeletionOutcome::deleted);
    CHECK_FALSE(fs::exists(f.card_root.path() / "IMG_0001.JPG"));
    CHECK(confirmed.removed_media().size() == 1);
}

TEST_CASE("une corbeille qui refuse garde le fichier et dit pourquoi")
{
    Fixture f;
    write_file(f.card_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "IMG_0001.JPG", jpeg);
    f.inventory();
    f.deleter.failing.insert(f.card_root.path() / "IMG_0001.JPG");
    DuplicatePlan plan;
    plan.deletions = {{f.ref(source, "IMG_0001.JPG"), f.ref(destination, "IMG_0001.JPG")}};
    const auto report = f.clean(plan);
    REQUIRE(report.entries.size() == 1);
    CHECK(report.entries[0].deletion == DeletionOutcome::failed);
    CHECK(report.entries[0].error == std::errc::permission_denied);
    CHECK(fs::exists(f.card_root.path() / "IMG_0001.JPG"));
}

TEST_CASE("une reference illisible empeche la suppression")
{
    Fixture f;
    write_file(f.card_root.path() / "IMG_0001.JPG", jpeg);
    write_file(f.library_root.path() / "IMG_0001.JPG", jpeg);
    f.inventory();
    fs::remove(f.library_root.path() / "IMG_0001.JPG");
    DuplicatePlan plan;
    plan.deletions = {{f.ref(source, "IMG_0001.JPG"), f.ref(destination, "IMG_0001.JPG")}};
    const auto report = f.clean(plan);
    REQUIRE(report.entries.size() == 1);
    CHECK(report.entries[0].outcome == CleanupEntry::Outcome::unreadable);
    CHECK(fs::exists(f.card_root.path() / "IMG_0001.JPG"));
}

TEST_CASE("une source sans chemin local ne se supprime pas encore")
{
    test_support::MemorySource phone;
    phone.contents["DCIM/IMG_0001.JPG"] = {1, 2, 3};
    phone.contents["DCIM/IMG_0002.JPG"] = {1, 2, 3};
    Inventory inventory;
    for (const auto* path : {"DCIM/IMG_0001.JPG", "DCIM/IMG_0002.JPG"}) {
        MediaItem item;
        item.entry.relative_path = path;
        item.entry.size = 3;
        inventory.media.push_back(item);
    }
    FakeDeleter deleter;
    DuplicatePlan plan;
    plan.deletions = {{{source, 1}, {source, 0}}};
    const auto report = clean_duplicates(phone, inventory, phone, Inventory{}, plan, deleter, true, {});
    REQUIRE(report.entries.size() == 1);
    CHECK(report.entries[0].deletion == DeletionOutcome::unsupported);
}

TEST_CASE("le menage s'arrete entre deux suppressions")
{
    Fixture f;
    write_file(f.card_root.path() / "a.jpg", jpeg);
    write_file(f.card_root.path() / "b.jpg", jpeg);
    write_file(f.library_root.path() / "a.jpg", jpeg);
    write_file(f.library_root.path() / "b.jpg", jpeg);
    f.inventory();
    DuplicatePlan plan;
    plan.deletions = {{f.ref(source, "a.jpg"), f.ref(destination, "a.jpg")},
                      {f.ref(source, "b.jpg"), f.ref(destination, "b.jpg")}};
    std::stop_source stop;
    stop.request_stop();
    const auto report = f.clean(plan, false, stop.get_token());
    CHECK(report.interrupted);
    CHECK(report.entries.empty());
    CHECK(fs::exists(f.card_root.path() / "a.jpg"));
}
