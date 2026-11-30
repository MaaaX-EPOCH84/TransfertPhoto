// Le transfert de bout en bout, sur des arborescences fabriquées sur disque :
// analyse, réponses, plan, ménage, copies ou déplacements, journal. Seule la
// corbeille est remplacée, pour ne jamais toucher à la vraie.

#include "core/dating.hpp"
#include "core/destination.hpp"
#include "core/directory_source.hpp"
#include "core/duplicates.hpp"
#include "core/implausible_date.hpp"
#include "core/journal.hpp"
#include "core/transfer.hpp"
#include "exif_samples.hpp"
#include "fake_deleter.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::FakeDeleter;
using test_support::TempDir;
using test_support::write_file;

namespace {

std::string photo(const std::string& date, char filler = 'Z')
{
    const auto jpeg = test_support::jpeg_with_capture_date(date);
    std::string bytes(jpeg.begin(), jpeg.end());
    bytes.append(200 * 1024, filler);
    return bytes;
}

std::string read_text(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Ce que fera la fenêtre, d'un bout à l'autre : analyser, recevoir les
// réponses, préparer le plan, transférer, écrire le journal.
struct Session {
    Session(fs::path card, fs::path library, fs::path journal_folder, FakeDeleter& used)
        : card_root(std::move(card)), library_root(std::move(library)), journals(std::move(journal_folder)),
          deleter(used)
    {
    }

    const fs::path card_root;
    const fs::path library_root;
    const fs::path journals;
    TransferOptions options;
    DateAnswers date_answers;
    DuplicateAnswers duplicate_answers;
    FakeDeleter& deleter;

    std::unique_ptr<DirectorySource> card;
    std::unique_ptr<DirectorySource> library;
    Inventory card_inventory;
    Inventory library_inventory;
    Dating card_dating;
    Dating library_dating;
    DuplicateSearch duplicates;
    TransferPlan plan;
    TransferReport report;
    fs::path journal;

    void analyse()
    {
        card = std::make_unique<DirectorySource>(card_root);
        library = std::make_unique<DirectorySource>(library_root);
        card_inventory = take_inventory(*card, {});
        library_inventory = take_destination_inventory(*library, {});
        card_dating = date_media(*card, card_inventory, {});
        library_dating = date_media(*library, library_inventory, {});
        duplicates = find_duplicates(*card, card_inventory, *library, library_inventory, {});
        const auto verdicts = judge_dates(card_dating, LocalDateTime{2030, 1, 1, 0, 0, 0, 0});
        const DestinationDate date_of = [this](std::size_t i) -> std::optional<LocalDateTime> {
            return library_dating.media[i].retained().value;
        };
        plan = plan_transfer(card_inventory, card_dating, verdicts, date_answers, library_inventory, duplicates,
                             duplicate_answers, options, date_of, free_space_at(library_root));
    }

    void transfer(std::stop_token stop = {}, const std::function<void(const TransferProgress&)>& on_progress = {})
    {
        REQUIRE(plan.ready());
        report = run_transfer(
            {*card, card_inventory, *library, library_inventory, library_root, plan, options, deleter, false}, stop,
            on_progress);
        JournalHeader header{{2026, 11, 30, 14, 5, 9, 0}, "Carte EOS_DIGITAL", library_root, options};
        std::error_code error;
        journal = write_journal(journals,
                                header,
                                journal_text(header, plan, report, card_inventory, library_inventory), error);
        REQUIRE_FALSE(error);
    }

    [[nodiscard]] std::string journal_text_written() const { return read_text(journal); }
};

struct Fixture {
    TempDir card;
    TempDir library;
    TempDir journals;
    FakeDeleter deleter;

    Session session() { return Session(card.path(), library.path(), journals.path(), deleter); }
    fs::path on_card(const std::string& path) const { return card.path() / path; }
    fs::path in_library(const std::string& path) const { return library.path() / path; }
};

void fill_card(const Fixture& f)
{
    write_file(f.on_card("DCIM/100CANON/IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(f.on_card("DCIM/100CANON/IMG_0001.xmp"), "<x/>");
    write_file(f.on_card("DCIM/100CANON/IMG_0002.JPG"), photo("2023:12:25 18:05:00"));
    write_file(f.on_card("DCIM/100CANON/IMG_0003.JPG"), photo("2024:01:02 09:00:00"));
    write_file(f.on_card("DCIM/100CANON/notes.txt"), "rien à voir");
}

} // namespace

TEST_CASE("d'une carte vers une bibliotheque, en copie")
{
    Fixture f;
    fill_card(f);
    auto s = f.session();
    s.analyse();
    s.transfer();

    CHECK(s.report.outcome == ScanOutcome::completed);
    CHECK(s.report.failures().empty());
    CHECK(read_text(f.in_library("2023/12/25/IMG_0001.JPG")) == photo("2023:12:25 18:04:00"));
    CHECK(read_text(f.in_library("2023/12/25/IMG_0001.xmp")) == "<x/>");
    CHECK(fs::exists(f.in_library("2023/12/25/IMG_0002.JPG")));
    CHECK(fs::exists(f.in_library("2024/01/02/IMG_0003.JPG")));
    CHECK_FALSE(fs::exists(f.in_library("2023/12/25/notes.txt")));
    CHECK(fs::exists(f.on_card("DCIM/100CANON/IMG_0001.JPG")));

    const auto journal = s.journal_text_written();
    CHECK(journal.find("Mode : copie · classement par date\n") != std::string::npos);
    CHECK(journal.find("  DCIM/100CANON/IMG_0001.JPG → 2023/12/25/IMG_0001.JPG : copié\n") != std::string::npos);
    CHECK(journal.find("  photos et vidéos transférées : 3\n") != std::string::npos);
}

TEST_CASE("d'une carte vers une bibliotheque, en deplacement")
{
    Fixture f;
    fill_card(f);
    auto s = f.session();
    s.options.mode = TransferMode::move;
    s.analyse();
    s.transfer();

    CHECK(s.report.failures().empty());
    CHECK_FALSE(fs::exists(f.on_card("DCIM/100CANON/IMG_0001.JPG")));
    CHECK_FALSE(fs::exists(f.on_card("DCIM/100CANON/IMG_0001.xmp")));
    CHECK(fs::exists(f.on_card("DCIM/100CANON/notes.txt")));
    CHECK(f.deleter.trashed.size() == 4);
    CHECK(s.journal_text_written().find(
              "  DCIM/100CANON/IMG_0002.JPG → 2023/12/25/IMG_0002.JPG : copié, vérifié, original mis à la corbeille\n")
          != std::string::npos);
}

TEST_CASE("relance apres un arret : ce qui est arrive revient en doublon, le reste passe")
{
    Fixture f;
    fill_card(f);
    {
        auto first = f.session();
        first.options.mode = TransferMode::move;
        first.analyse();
        std::stop_source stop;
        first.transfer(stop.get_token(), [&](const TransferProgress& progress) {
            if (progress.files_done == 1)
                stop.request_stop();
        });
        REQUIRE(first.report.outcome == ScanOutcome::interrupted);
        CHECK(first.journal_text_written().find("non tenté, le transfert s'est arrêté avant") != std::string::npos);
    }
    // L'original de la première photo est parti ; on remet une copie sur la
    // carte, comme si l'arrêt avait eu lieu juste avant sa suppression.
    write_file(f.on_card("DCIM/100CANON/IMG_0001.JPG"), photo("2023:12:25 18:04:00"));

    auto again = f.session();
    again.options.mode = TransferMode::move;
    again.duplicate_answers.all_between = BetweenChoice::skip_and_delete_source;
    again.analyse();
    CHECK(again.duplicates.groups.size() == 1);
    again.transfer();

    CHECK(again.report.failures().empty());
    REQUIRE(again.report.cleanup.entries.size() == 1);
    CHECK(again.report.cleanup.entries[0].deletion == DeletionOutcome::trashed);
    CHECK_FALSE(fs::exists(f.on_card("DCIM/100CANON/IMG_0001.JPG")));
    CHECK(fs::exists(f.in_library("2023/12/25/IMG_0002.JPG")));
    CHECK(fs::exists(f.in_library("2024/01/02/IMG_0003.JPG")));
    CHECK_FALSE(fs::exists(f.in_library("2023/12/25/IMG_0001 (2).JPG")));
}

TEST_CASE("une photo differente du meme nom recoit un numero, sans rien ecraser")
{
    Fixture f;
    write_file(f.on_card("IMG_0001.JPG"), photo("2023:12:25 18:04:00"));
    write_file(f.in_library("2023/12/25/IMG_0001.JPG"), photo("2023:12:25 18:04:00", 'Y'));
    auto s = f.session();
    s.analyse();
    s.transfer();
    CHECK(read_text(f.in_library("2023/12/25/IMG_0001.JPG")) == photo("2023:12:25 18:04:00", 'Y'));
    CHECK(read_text(f.in_library("2023/12/25/IMG_0001 (2).JPG")) == photo("2023:12:25 18:04:00"));
}

TEST_CASE("un fichier qui a change reste en place et les autres passent")
{
    Fixture f;
    fill_card(f);
    auto s = f.session();
    s.options.mode = TransferMode::move;
    s.analyse();
    write_file(f.on_card("DCIM/100CANON/IMG_0002.JPG"), "abîmée depuis l'analyse");
    s.transfer();
    REQUIRE(s.report.failures().size() == 1);
    CHECK(fs::exists(f.on_card("DCIM/100CANON/IMG_0002.JPG")));
    CHECK_FALSE(fs::exists(f.in_library("2023/12/25/IMG_0002.JPG")));
    CHECK(fs::exists(f.in_library("2024/01/02/IMG_0003.JPG")));
    CHECK(s.journal_text_written().find("IMG_0002.JPG : échec : l'original a changé depuis l'analyse")
          != std::string::npos);
}

TEST_CASE("le menage des doublons de la bibliotheque passe avant le transfert")
{
    Fixture f;
    write_file(f.on_card("IMG_0005.JPG"), photo("2024:05:05 05:05:05"));
    write_file(f.in_library("2023/12/25/IMG_0009.JPG"), photo("2023:12:25 10:00:00"));
    write_file(f.in_library("Vrac/IMG_0009.JPG"), photo("2023:12:25 10:00:00"));
    auto s = f.session();
    s.duplicate_answers.all_within_destination = WithinDestinationChoice::keep_one;
    s.analyse();
    s.transfer();
    CHECK_FALSE(fs::exists(f.in_library("Vrac/IMG_0009.JPG")));
    CHECK(fs::exists(f.in_library("2023/12/25/IMG_0009.JPG")));
    CHECK(fs::exists(f.in_library("2024/05/05/IMG_0005.JPG")));
    CHECK(s.journal_text_written().find("  destination : Vrac/IMG_0009.JPG : mis à la corbeille\n")
          != std::string::npos);
}

TEST_CASE("une horloge jamais reglee va dans __A_TRIER__ sur demande")
{
    Fixture f;
    write_file(f.on_card("IMG_0001.JPG"), photo("2000:01:01 00:03:00"));
    auto s = f.session();
    s.analyse();
    CHECK_FALSE(s.plan.ready());
    CHECK(s.plan.pending_dates.size() == 1);

    s.date_answers.all = ImplausibleDateChoice::to_sort;
    s.analyse();
    s.transfer();
    CHECK(fs::exists(f.in_library("__A_TRIER__/2000/01/01/IMG_0001.JPG")));
}

TEST_CASE("classement decoche, tout arrive a plat")
{
    Fixture f;
    fill_card(f);
    auto s = f.session();
    s.options.sort_by_date = false;
    s.analyse();
    s.transfer();
    CHECK(fs::exists(f.in_library("IMG_0001.JPG")));
    CHECK(fs::exists(f.in_library("IMG_0001.xmp")));
    CHECK(fs::exists(f.in_library("IMG_0003.JPG")));
    CHECK_FALSE(fs::exists(f.in_library("2023")));
    CHECK(s.journal_text_written().find("Mode : copie · à plat\n") != std::string::npos);
}
