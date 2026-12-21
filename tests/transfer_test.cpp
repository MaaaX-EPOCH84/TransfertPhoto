#include "core/transfer.hpp"

#include "core/dating.hpp"
#include "core/destination.hpp"
#include "core/directory_source.hpp"
#include "core/duplicates.hpp"
#include "core/implausible_date.hpp"
#include "exif_samples.hpp"
#include "fake_deleter.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>
#include <optional>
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

// Une photo datée, grossie au-delà d'un bloc pour que la progression avance.
std::string photo(const std::string& date, std::size_t filler = 1500 * 1024)
{
    const auto jpeg = test_support::jpeg_with_capture_date(date);
    std::string bytes(jpeg.begin(), jpeg.end());
    bytes.append(filler, '\x5A');
    return bytes;
}

std::string read_text(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Tout l'enchaînement, de l'inventaire au plan, puis le transfert.
struct Pipeline {
    TempDir card_root;
    TempDir library_root;
    std::unique_ptr<DirectorySource> card;
    std::unique_ptr<DirectorySource> library;
    Inventory card_inventory;
    Inventory library_inventory;
    Dating card_dating;
    Dating library_dating;
    DuplicateSearch duplicates;
    TransferPlan plan;
    TransferOptions options;
    DuplicateAnswers duplicate_answers;
    FakeDeleter deleter;
    // Les séries et les photos désélectionnées, par leur chemin sur la carte.
    std::vector<std::vector<std::string>> series_paths;
    std::vector<std::string> deselected;

    std::size_t index_of(const std::string& relative) const
    {
        for (std::size_t i = 0; i < card_inventory.media.size(); ++i)
            if (card_inventory.media[i].entry.relative_path == relative)
                return i;
        FAIL("pas dans l'inventaire : " << relative);
        return 0;
    }

    void prepare()
    {
        card = std::make_unique<DirectorySource>(card_root.path());
        library = std::make_unique<DirectorySource>(library_root.path());
        card_inventory = take_inventory(*card, {});
        library_inventory = take_destination_inventory(*library, {});
        card_dating = date_media(*card, card_inventory, {});
        library_dating = date_media(*library, library_inventory, {});
        duplicates = find_duplicates(*card, card_inventory, *library, library_inventory, {});
        const auto verdicts = judge_dates(card_dating, LocalDateTime{2030, 1, 1, 0, 0, 0, 0});
        const DestinationDate date_of = [this](std::size_t i) -> std::optional<LocalDateTime> {
            return library_dating.media[i].retained().value;
        };
        std::vector<bool> selected(card_inventory.media.size(), true);
        for (const auto& path : deselected)
            selected[index_of(path)] = false;
        std::vector<PhotoSeries> series;
        for (const auto& paths : series_paths) {
            PhotoSeries one;
            for (const auto& path : paths)
                one.shots.push_back({index_of(path), {}});
            series.push_back(std::move(one));
        }
        plan = plan_transfer(card_inventory, card_dating, verdicts, {}, library_inventory, duplicates,
                             duplicate_answers, options, date_of, std::nullopt, selected, series);
        REQUIRE(plan.ready());
    }

    TransferReport run(std::stop_token stop = {}, const std::function<void(const TransferProgress&)>& on_progress = {},
                       bool confirmed = false)
    {
        return run_transfer({*card, card_inventory, *library, library_inventory, library_root.path(), plan, options,
                             deleter, confirmed},
                            stop, on_progress);
    }

    fs::path in_library(const std::string& relative) const { return library_root.path() / relative; }
    fs::path on_card(const std::string& relative) const { return card_root.path() / relative; }
};

} // namespace

TEST_CASE("en copie, chaque photo arrive dans le dossier de sa date avec ses accompagnants")
{
    Pipeline p;
    write_file(p.on_card("DCIM/IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("DCIM/IMG_0001.xmp"), "<x/>");
    write_file(p.on_card("DCIM/IMG_0002.JPG"), photo("2024:01:02 09:00:00"));
    p.prepare();

    const auto report = p.run();
    CHECK(report.outcome == ScanOutcome::completed);
    REQUIRE(report.files.size() == 2);
    CHECK(report.failures().empty());
    CHECK(read_text(p.in_library("2023/12/25/IMG_0001.JPG")) == photo("2023:12:25 18:04:00"));
    CHECK(read_text(p.in_library("2023/12/25/IMG_0001.xmp")) == "<x/>");
    CHECK(fs::exists(p.in_library("2024/01/02/IMG_0002.JPG")));
    // La copie ne touche pas à la carte, et ne relit pas sans qu'on le demande.
    CHECK(fs::exists(p.on_card("DCIM/IMG_0001.JPG")));
    CHECK_FALSE(report.files[0].media.verified);
    CHECK(p.deleter.trashed.empty());
}

TEST_CASE("en copie, la relecture se fait sur demande")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    p.options.verify_copies = true;
    p.prepare();
    const auto report = p.run();
    REQUIRE(report.files.size() == 1);
    CHECK(report.files[0].media.verified);
}

TEST_CASE("en deplacement, l'original ne part qu'une fois la copie verifiee")
{
    Pipeline p;
    write_file(p.on_card("DCIM/IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("DCIM/IMG_0001.xmp"), "<x/>");
    p.options.mode = TransferMode::move;
    p.prepare();

    const auto report = p.run();
    REQUIRE(report.files.size() == 1);
    const auto& file = report.files[0];
    CHECK(file.media.verified);
    CHECK(file.media.source_deletion == DeletionOutcome::trashed);
    REQUIRE(file.companions.size() == 1);
    CHECK(file.companions[0].source_deletion == DeletionOutcome::trashed);
    CHECK_FALSE(fs::exists(p.on_card("DCIM/IMG_0001.JPG")));
    CHECK_FALSE(fs::exists(p.on_card("DCIM/IMG_0001.xmp")));
    CHECK(fs::exists(p.in_library("2023/12/25/IMG_0001.JPG")));
    CHECK(fs::exists(p.in_library("2023/12/25/IMG_0001.xmp")));
}

TEST_CASE("en deplacement, un accompagnant qui echoue garde toute la photo sur la carte")
{
    Pipeline p;
    write_file(p.on_card("DCIM/IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("DCIM/IMG_0001.xmp"), "<x/>");
    p.options.mode = TransferMode::move;
    p.prepare();
    // L'accompagnant disparaît entre le récapitulatif et le transfert.
    fs::remove(p.on_card("DCIM/IMG_0001.xmp"));

    const auto report = p.run();
    REQUIRE(report.files.size() == 1);
    CHECK_FALSE(report.files[0].succeeded());
    CHECK(report.files[0].companions[0].outcome == CopyResult::Outcome::read_failed);
    CHECK_FALSE(report.files[0].media.source_deletion);
    CHECK(fs::exists(p.on_card("DCIM/IMG_0001.JPG")));
    CHECK(report.outcome == ScanOutcome::completed);
}

TEST_CASE("sur une carte sans corbeille, l'original reste sans la double confirmation")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    p.options.mode = TransferMode::move;
    p.prepare();
    p.deleter.trash_available = false;

    const auto kept = p.run();
    CHECK(kept.files[0].media.source_deletion == DeletionOutcome::no_trash);
    CHECK(fs::exists(p.on_card("IMG_0001.JPG")));
}

TEST_CASE("une erreur sur un fichier n'arrete pas les autres")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("IMG_0001.xmp"), "<x/>");
    write_file(p.on_card("IMG_0002.JPG"), photo("2023:12:25 18:05:00"));
    p.options.mode = TransferMode::move;
    p.prepare();
    // Raccourcie depuis l'inventaire : elle a changé, on n'y touche pas.
    write_file(p.on_card("IMG_0001.JPG"), "abîmée");

    const auto report = p.run();
    CHECK(report.outcome == ScanOutcome::completed);
    REQUIRE(report.files.size() == 2);
    CHECK(report.files[0].media.outcome == CopyResult::Outcome::changed);
    CHECK(fs::exists(p.on_card("IMG_0001.JPG")));
    // Son accompagnant ne part pas sans elle.
    CHECK(report.files[0].companions.empty());
    CHECK_FALSE(fs::exists(p.in_library("2023/12/25/IMG_0001.xmp")));
    CHECK(report.files[1].succeeded());
    CHECK(report.failures().size() == 1);
}

TEST_CASE("une source qui disparait arrete le transfert")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("IMG_0002.JPG"), photo("2023:12:25 18:05:00"));
    p.prepare();
    fs::remove_all(p.card_root.path());

    const auto report = p.run();
    CHECK(report.outcome == ScanOutcome::source_unavailable);
    CHECK(report.files.size() == 1);
}

TEST_CASE("un arret en cours de copie laisse ce qui est fait et rien d'inacheve")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("IMG_0002.JPG"), photo("2023:12:25 18:05:00"));
    p.prepare();
    std::stop_source stop;
    std::vector<TransferProgress> seen;
    const auto report = p.run(stop.get_token(), [&](const TransferProgress& progress) {
        seen.push_back(progress);
        if (progress.files_done == 1)
            stop.request_stop();
    });
    CHECK(report.outcome == ScanOutcome::interrupted);
    CHECK(fs::exists(p.in_library("2023/12/25/IMG_0001.JPG")));
    CHECK_FALSE(fs::exists(p.in_library("2023/12/25/IMG_0002.JPG")));
    CHECK_FALSE(fs::exists(p.in_library("2023/12/25/.IMG_0002.JPG.transfertphoto")));
    REQUIRE_FALSE(seen.empty());
    CHECK(seen.back().files_total == 2);
    CHECK(seen.back().bytes_total == p.plan.bytes_to_write);
}

TEST_CASE("un nom pris entre le recapitulatif et la copie passe au numero suivant")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("IMG_0001.xmp"), "<x/>");
    p.prepare();
    write_file(p.in_library("2023/12/25/IMG_0001.JPG"), "arrivee entre-temps");

    const auto report = p.run();
    REQUIRE(report.files.size() == 1);
    CHECK(report.files[0].succeeded());
    CHECK(report.files[0].media.destination == p.in_library("2023/12/25/IMG_0001 (2).JPG"));
    CHECK(fs::exists(p.in_library("2023/12/25/IMG_0001 (2).xmp")));
    CHECK(read_text(p.in_library("2023/12/25/IMG_0001.JPG")) == "arrivee entre-temps");
}

TEST_CASE("les temporaires d'avant s'effacent et le menage passe avant les copies")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.in_library("2023/12/25/IMG_0009.JPG"), photo("2020:01:01 00:00:00"));
    write_file(p.in_library("Divers/IMG_0009.JPG"), photo("2020:01:01 00:00:00"));
    write_file(p.in_library("2023/12/25/.IMG_0007.JPG.transfertphoto"), "reste");
    p.duplicate_answers.all_within_destination = WithinDestinationChoice::keep_one;
    p.prepare();

    const auto report = p.run();
    CHECK(report.leftovers_removed == 1);
    REQUIRE(report.cleanup.entries.size() == 1);
    CHECK(report.cleanup.entries[0].deletion == DeletionOutcome::trashed);
    CHECK_FALSE(fs::exists(p.in_library("Divers/IMG_0009.JPG")));
    CHECK(fs::exists(p.in_library("2023/12/25/IMG_0001.JPG")));
}

TEST_CASE("la progression couvre aussi la relecture des copies")
{
    Pipeline p;
    write_file(p.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    p.options.mode = TransferMode::move;
    p.prepare();
    TransferProgress last;
    (void)p.run({}, [&](const TransferProgress& progress) { last = progress; });
    CHECK(last.bytes_total == 2 * p.plan.bytes_to_write);
    CHECK(last.bytes_done == last.bytes_total);
    CHECK(last.files_done == 1);
}

TEST_CASE("en deplacement, les ecartees d'une serie partent a la corbeille apres une gardee arrivee")
{
    Pipeline p;
    write_file(p.on_card("S/1.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("S/2.JPG"), photo("2023:12:25 18:04:01"));
    write_file(p.on_card("S/2.xmp"), "<x/>");
    write_file(p.on_card("S/3.JPG"), photo("2023:12:25 18:04:02"));
    p.series_paths = {{"S/1.JPG", "S/2.JPG", "S/3.JPG"}};
    p.deselected = {"S/2.JPG", "S/3.JPG"};
    p.options.mode = TransferMode::move;
    p.options.trash_set_aside = true;
    p.prepare();

    const auto report = p.run();
    CHECK(report.outcome == ScanOutcome::completed);
    REQUIRE(report.files.size() == 1);
    REQUIRE(report.set_aside.size() == 3);
    CHECK(report.set_aside[0].media_index == p.index_of("S/2.JPG"));
    CHECK_FALSE(report.set_aside[0].companion);
    CHECK(report.set_aside[0].series == 1);
    CHECK(report.set_aside[0].outcome == SetAsideEntry::Outcome::removed);
    CHECK(report.set_aside[0].deletion == DeletionOutcome::trashed);
    CHECK(report.set_aside[1].companion == std::optional<std::size_t>{0});
    CHECK(report.set_aside[1].deletion == DeletionOutcome::trashed);
    CHECK(report.set_aside[2].media_index == p.index_of("S/3.JPG"));
    // La gardée d'abord, puis les écartées, rien de copié d'elles.
    REQUIRE(p.deleter.trashed.size() == 4);
    CHECK(p.deleter.trashed[0] == p.on_card("S/1.JPG"));
    CHECK(p.deleter.trashed[1] == p.on_card("S/2.JPG"));
    CHECK(p.deleter.trashed[2] == p.on_card("S/2.xmp"));
    CHECK(p.deleter.trashed[3] == p.on_card("S/3.JPG"));
    CHECK_FALSE(fs::exists(p.in_library("2023/12/25/S/2.JPG")));
    CHECK_FALSE(fs::exists(p.in_library("2023/12/25/2.JPG")));
}

TEST_CASE("une serie dont aucune gardee n'est arrivee garde ses ecartees")
{
    Pipeline p;
    write_file(p.on_card("S/1.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("S/2.JPG"), photo("2023:12:25 18:04:01"));
    write_file(p.on_card("S/2.xmp"), "<x/>");
    p.series_paths = {{"S/1.JPG", "S/2.JPG"}};
    p.deselected = {"S/2.JPG"};
    p.options.mode = TransferMode::move;
    p.options.trash_set_aside = true;
    p.prepare();
    // La gardée change depuis l'analyse : elle n'arrive pas.
    write_file(p.on_card("S/1.JPG"), "abîmée");

    const auto report = p.run();
    REQUIRE(report.failures().size() == 1);
    REQUIRE(report.set_aside.size() == 2);
    CHECK(report.set_aside[0].outcome == SetAsideEntry::Outcome::series_unsafe);
    CHECK(report.set_aside[1].outcome == SetAsideEntry::Outcome::carrier_kept);
    CHECK(p.deleter.trashed.empty());
    CHECK(fs::exists(p.on_card("S/2.JPG")));
    CHECK(fs::exists(p.on_card("S/2.xmp")));
}

TEST_CASE("les ecartees d'une serie restent en copie, ou sans qu'on demande la corbeille")
{
    for (const auto mode : {TransferMode::copy, TransferMode::move}) {
        Pipeline p;
        write_file(p.on_card("S/1.JPG"), photo("2023:12:25 18:04:00"));
        write_file(p.on_card("S/2.JPG"), photo("2023:12:25 18:04:01"));
        p.series_paths = {{"S/1.JPG", "S/2.JPG"}};
        p.deselected = {"S/2.JPG"};
        p.options.mode = mode;
        p.options.trash_set_aside = mode == TransferMode::copy;
        p.prepare();

        const auto report = p.run();
        CHECK(report.files.size() == 1);
        CHECK(report.set_aside.empty());
        CHECK(fs::exists(p.on_card("S/2.JPG")));
        CHECK(p.deleter.trashed.size() == (mode == TransferMode::move ? 1u : 0u));
    }
}

TEST_CASE("sur une carte sans corbeille, les ecartees restent sans la double confirmation")
{
    Pipeline p;
    write_file(p.on_card("S/1.JPG"), photo("2023:12:25 18:04:00"));
    write_file(p.on_card("S/2.JPG"), photo("2023:12:25 18:04:01"));
    p.series_paths = {{"S/1.JPG", "S/2.JPG"}};
    p.deselected = {"S/2.JPG"};
    p.options.mode = TransferMode::move;
    p.options.trash_set_aside = true;
    p.prepare();
    p.deleter.trash_available = false;

    const auto kept = p.run();
    REQUIRE(kept.set_aside.size() == 1);
    CHECK(kept.set_aside[0].deletion == DeletionOutcome::no_trash);
    CHECK(fs::exists(p.on_card("S/2.JPG")));

    const auto confirmed = p.run({}, {}, true);
    REQUIRE(confirmed.set_aside.size() == 1);
    CHECK(confirmed.set_aside[0].deletion == DeletionOutcome::deleted);
    CHECK_FALSE(fs::exists(p.on_card("S/2.JPG")));
}
