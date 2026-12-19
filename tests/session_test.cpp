#include "core/session.hpp"

#include "core/directory_source.hpp"
#include "exif_samples.hpp"
#include "fake_deleter.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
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

std::string photo(const std::string& date)
{
    const auto jpeg = test_support::jpeg_with_capture_date(date);
    std::string bytes(jpeg.begin(), jpeg.end());
    bytes.append(100 * 1024, 'Z');
    return bytes;
}

const LocalDateTime now{2030, 1, 1, 0, 0, 0, 0};

std::size_t index_of(const Inventory& inventory, const std::string& path)
{
    const auto found = std::ranges::find(inventory.media, path, [](const MediaItem& m) { return m.entry.relative_path; });
    REQUIRE(found != inventory.media.end());
    return static_cast<std::size_t>(found - inventory.media.begin());
}

struct Fixture {
    TempDir card_root;
    TempDir library_root;
    DirectorySource card{card_root.path()};
    DirectorySource library{library_root.path()};

    Fixture()
    {
        write_file(card_root.path() / "DCIM" / "IMG_0001.JPG", photo("2023:12:25 18:04:00"));
        write_file(card_root.path() / "DCIM" / "IMG_0001.xmp", "<x/>");
        write_file(card_root.path() / "DCIM" / "IMG_0002.JPG", photo("2000:01:01 00:03:00"));
        write_file(card_root.path() / "DCIM" / "IMG_0003.JPG", photo("2024:01:02 09:00:00"));
        write_file(card_root.path() / "COPIE" / "IMG_0003.JPG", photo("2024:01:02 09:00:00"));
    }

    Analysis analysis(std::stop_token stop = {}, const std::function<void(const AnalysisProgress&)>& on = {})
    {
        return analyse(card, library, library_root.path(), now, stop, on);
    }
};

} // namespace

TEST_CASE("l'analyse passe par ses phases dans l'ordre et rend tout ce que montre la fenetre")
{
    Fixture f;
    std::vector<AnalysisPhase> phases;
    const auto analysis = f.analysis({}, [&](const AnalysisProgress& progress) {
        if (phases.empty() || phases.back() != progress.phase)
            phases.push_back(progress.phase);
    });
    CHECK(analysis.outcome == ScanOutcome::completed);
    CHECK(analysis.source.media.size() == 4);
    CHECK(analysis.verdicts.size() == 4);
    CHECK(analysis.duplicates.groups.size() == 1);
    CHECK(analysis.free_space);
    CHECK(phases
          == std::vector{AnalysisPhase::source_scan, AnalysisPhase::source_signatures, AnalysisPhase::source_dates,
                         AnalysisPhase::duplicate_heads, AnalysisPhase::duplicate_wholes});
}

TEST_CASE("une analyse interrompue ou sans source le dit")
{
    Fixture f;
    std::stop_source stop;
    stop.request_stop();
    CHECK(f.analysis(stop.get_token()).outcome == ScanOutcome::interrupted);

    fs::remove_all(f.card_root.path());
    const auto lost = f.analysis();
    CHECK(lost.outcome == ScanOutcome::source_unavailable);
    CHECK_FALSE(lost.destination_lost);
}

TEST_CASE("la selection retire ses membres des groupes de doublons")
{
    DuplicateSearch search;
    search.groups.push_back({{{Side::source, 0}, {Side::source, 1}}, 10, {}});
    search.groups.push_back({{{Side::source, 2}, {Side::destination, 0}, {Side::destination, 1}}, 10, {}});
    search.groups.push_back({{{Side::destination, 2}, {Side::destination, 3}}, 10, {}});

    const auto all = restrict_to_selection(search, {});
    CHECK(all.groups.size() == 3);

    const auto restricted = restrict_to_selection(search, {true, false, false});
    REQUIRE(restricted.groups.size() == 2);
    // La copie de la source sort ; les deux de la destination restent entre elles.
    CHECK(restricted.groups[0].members
          == std::vector<FileRef>{{Side::destination, 0}, {Side::destination, 1}});
    CHECK(restricted.groups[1].members
          == std::vector<FileRef>{{Side::destination, 2}, {Side::destination, 3}});
}

TEST_CASE("tout est selectionne apres l'analyse, et desselectionner laisse sur la source")
{
    Fixture f;
    TransferSession session(f.analysis());
    CHECK(std::ranges::all_of(session.selection(), [](bool chosen) { return chosen; }));

    // Une date invraisemblable et un doublon : deux questions.
    auto plan = session.plan();
    CHECK(plan.pending_dates.size() == 1);
    CHECK(plan.pending_duplicates.size() == 1);

    // La photo à la date invraisemblable, désélectionnée, ne se demande plus.
    const auto& source = session.analysis().source;
    session.select(index_of(source, "DCIM/IMG_0002.JPG"), false);
    plan = session.plan();
    CHECK(plan.pending_dates.empty());
    CHECK(plan.pending_duplicates.size() == 1);

    // Une des deux copies désélectionnée : plus de doublon.
    session.select(index_of(source, "COPIE/IMG_0003.JPG"), false);
    CHECK(session.duplicates().groups.empty());
    plan = session.plan();
    REQUIRE(plan.ready());
    CHECK(plan.operations.size() == 2);
    CHECK(plan.not_selected
          == std::vector<std::size_t>{index_of(source, "COPIE/IMG_0003.JPG"), index_of(source, "DCIM/IMG_0002.JPG")});

    session.select_all(false);
    CHECK(session.plan().operations.empty());
}

TEST_CASE("changer la selection efface les reponses propres, pas appliquer a tous")
{
    Fixture f;
    TransferSession session(f.analysis());
    session.duplicate_answers().groups.resize(1);
    session.duplicate_answers().groups[0].within_source = WithinSourceChoice::transfer_all;
    session.duplicate_answers().all_between = BetweenChoice::skip;
    session.select(0, false);
    CHECK(session.duplicate_answers().groups.empty());
    CHECK(session.duplicate_answers().all_between == BetweenChoice::skip);
}

TEST_CASE("la selection se donne d'un coup, comme la grille la tient")
{
    Fixture f;
    TransferSession session(f.analysis());
    const auto& source = session.analysis().source;
    session.duplicate_answers().groups.resize(1);
    session.duplicate_answers().all_between = BetweenChoice::skip;

    // La même sélection : rien ne change, les réponses restent.
    session.set_selection(std::vector<bool>(source.media.size(), true));
    CHECK(session.duplicate_answers().groups.size() == 1);

    // Une sélection qui n'a pas le bon nombre de rangs est ignorée.
    session.set_selection({false});
    CHECK(std::ranges::all_of(session.selection(), [](bool chosen) { return chosen; }));
    CHECK(session.duplicate_answers().groups.size() == 1);

    // Deux photos retirées d'un coup : comme deux select().
    auto selected = session.selection();
    selected[index_of(source, "DCIM/IMG_0002.JPG")] = false;
    selected[index_of(source, "COPIE/IMG_0003.JPG")] = false;
    session.set_selection(selected);
    CHECK(session.selection() == selected);
    CHECK(session.duplicates().groups.empty());
    CHECK(session.duplicate_answers().groups.empty());
    CHECK(session.duplicate_answers().all_between == BetweenChoice::skip);
    const auto plan = session.plan();
    REQUIRE(plan.ready());
    CHECK(plan.not_selected.size() == 2);
}

TEST_CASE("le plan dit ce qui sera supprime de chaque cote")
{
    Fixture f;
    // Quatre copies identiques déjà dans la bibliothèque : le ménage y en
    // supprime plus qu'à la source, et un côté pris pour l'autre se voit.
    write_file(f.library_root.path() / "2022" / "A.JPG", photo("2022:05:01 10:00:00"));
    write_file(f.library_root.path() / "vrac" / "B.JPG", photo("2022:05:01 10:00:00"));
    write_file(f.library_root.path() / "vrac" / "C.JPG", photo("2022:05:01 10:00:00"));
    write_file(f.library_root.path() / "vrac" / "D.JPG", photo("2022:05:01 10:00:00"));
    // Les deux copies de la source portent le même .xmp.
    write_file(f.card_root.path() / "DCIM" / "IMG_0003.xmp", "<y/>");
    write_file(f.card_root.path() / "COPIE" / "IMG_0003.xmp", "<y/>");
    TransferSession session(f.analysis());
    session.date_answers().all = ImplausibleDateChoice::to_sort;
    session.duplicate_answers().all_within_source = WithinSourceChoice::transfer_one;
    session.duplicate_answers().all_within_destination = WithinDestinationChoice::leave;

    // En copie, rien ne se supprime.
    auto plan = session.plan();
    REQUIRE(plan.ready());
    auto deletions = planned_deletions(plan, TransferMode::copy);
    CHECK(deletions.source == 0);
    CHECK(deletions.destination == 0);

    // En déplacement, chaque photo transférée et ses accompagnants partent
    // de la source : IMG_0001 et son .xmp, IMG_0002, une IMG_0003 et son
    // .xmp ; l'autre copie reste.
    session.options().mode = TransferMode::move;
    plan = session.plan();
    REQUIRE(plan.ready());
    deletions = planned_deletions(plan, TransferMode::move);
    CHECK(deletions.source == 5);
    CHECK(deletions.destination == 0);

    // Le ménage s'y ajoute : l'autre copie de la source et son .xmp, jumeau
    // de celui qui part, et trois des quatre copies de la bibliothèque.
    session.duplicate_answers().all_within_source = WithinSourceChoice::transfer_one_delete_others;
    session.duplicate_answers().all_within_destination = WithinDestinationChoice::keep_one;
    plan = session.plan();
    REQUIRE(plan.ready());
    deletions = planned_deletions(plan, TransferMode::move);
    CHECK(deletions.source == 7);
    CHECK(deletions.destination == 3);
    CHECK(plan.duplicates.companion_deletions.size() == 1);
}

TEST_CASE("le transfert d'une session ecrit son journal")
{
    Fixture f;
    TempDir journals;
    FakeDeleter deleter;
    TransferSession session(f.analysis());
    session.date_answers().all = ImplausibleDateChoice::to_sort;
    session.duplicate_answers().all_within_source = WithinSourceChoice::transfer_one;
    const auto plan = session.plan();
    REQUIRE(plan.ready());

    const auto run = carry_out(session, plan, f.card, f.library, f.library_root.path(), "Carte", now,
                               journals.path(), deleter, false, {});
    CHECK(run.report.failures().empty());
    CHECK_FALSE(run.journal_error);
    REQUIRE(fs::exists(run.journal));
    std::ifstream file(run.journal, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(file), {});
    CHECK(text.find("Source : Carte\n") != std::string::npos);
    CHECK(fs::exists(f.library_root.path() / "__A_TRIER__" / "2000" / "01" / "01" / "IMG_0002.JPG"));
    CHECK(fs::exists(f.library_root.path() / "2023" / "12" / "25" / "IMG_0001.xmp"));
}

TEST_CASE("les series voient la date qui classera chaque photo et les empreintes connues")
{
    Fixture f;
    TransferSession session(f.analysis());
    const auto& analysis = session.analysis();
    const auto first = index_of(analysis.source, "DCIM/IMG_0001.JPG");
    const auto unset = index_of(analysis.source, "DCIM/IMG_0002.JPG");
    const auto& unset_dates = analysis.source_dating.media[unset];
    REQUIRE_FALSE(analysis.verdicts[unset].plausible());
    REQUIRE(analysis.verdicts[unset].replacement);
    const auto replacement = unset_dates.candidates[*analysis.verdicts[unset].replacement].value;
    const LocalDateTime clock_unset{2000, 1, 1, 0, 3, 0, 0};

    // Une liste d'empreintes plus courte que la source : les dernières n'en
    // ont pas.
    std::vector<std::optional<std::uint64_t>> fingerprints(analysis.source.media.size() - 1);
    fingerprints[first] = 0x1234;
    const auto last = analysis.source.media.size() - 1;

    SECTION("sans reponse, la date preselectionnee : la suivante vraisemblable")
    {
        const auto candidates = session.series_candidates(fingerprints);
        REQUIRE(candidates.size() == analysis.source.media.size());
        CHECK(candidates[first].relative_path == "DCIM/IMG_0001.JPG");
        CHECK(candidates[first].format == MediaFormat::jpeg);
        CHECK(candidates[first].date == LocalDateTime{2023, 12, 25, 18, 4, 0, 0});
        CHECK(candidates[first].fingerprint == 0x1234u);
        CHECK(candidates[unset].date == replacement);
        CHECK(candidates[unset].date != clock_unset);
        CHECK_FALSE(candidates[unset].fingerprint);
        CHECK_FALSE(candidates[last].fingerprint);
    }
    SECTION("la reponse propre a la photo l'emporte")
    {
        session.date_answers().all = ImplausibleDateChoice::use_next;
        session.date_answers().media.resize(unset + 1);
        session.date_answers().media[unset] = ImplausibleDateChoice::keep;
        CHECK(session.series_candidates(fingerprints)[unset].date == clock_unset);
    }
    SECTION("appliquer a tous vaut pour la photo sans reponse propre")
    {
        session.date_answers().all = ImplausibleDateChoice::to_sort;
        CHECK(session.series_candidates(fingerprints)[unset].date == clock_unset);
    }
}
