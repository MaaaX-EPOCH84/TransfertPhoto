#include "core/journal.hpp"

#include "core/version.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::TempDir;

namespace {

MediaItem item(const std::string& path, std::vector<std::string> companions = {})
{
    MediaItem result;
    result.entry.relative_path = path;
    for (const auto& companion : companions) {
        CompanionFile file;
        file.entry.relative_path = companion;
        result.companions.push_back(file);
    }
    return result;
}

CopiedFile copied(const std::string& source, const fs::path& destination, bool verified = false)
{
    CopiedFile file;
    file.source_path = source;
    file.destination = destination;
    file.verified = verified;
    return file;
}

// Un transfert en déplacement : une photo et son .xmp arrivées, une en échec,
// une non tentée, un doublon non transféré, une écartée pour sa date, et un
// ménage dans la destination.
struct Fixture {
    fs::path root = fs::path("/photos");
    Inventory source;
    Inventory destination;
    TransferPlan plan;
    TransferReport report;
    JournalHeader header;

    Fixture()
    {
        source.media = {item("DCIM/IMG_0001.JPG", {"DCIM/IMG_0001.xmp"}), item("DCIM/IMG_0002.JPG"),
                        item("DCIM/IMG_0003.JPG"), item("DCIM/IMG_0004.JPG"), item("DCIM/IMG_0005.JPG")};
        destination.media = {item("2023/12/25/IMG_0009.JPG"), item("Divers/IMG_0009.JPG")};

        plan.operations = {{0, "2023/12/25", "IMG_0001.JPG", {"IMG_0001.xmp"}, {}, DateOrigin::metadata, 0},
                           {1, "2023/12/25", "IMG_0002.JPG", {}, {}, DateOrigin::metadata, 0},
                           {2, "2023/12/26", "IMG_0003.JPG", {}, {}, DateOrigin::file_name, 0}};
        plan.duplicates.not_transferred = {3};
        plan.skipped_for_date = {4};

        FileTransfer first;
        first.media_index = 0;
        first.media = copied("DCIM/IMG_0001.JPG", root / "2023/12/25/IMG_0001.JPG", true);
        first.media.source_deletion = DeletionOutcome::trashed;
        first.companions = {copied("DCIM/IMG_0001.xmp", root / "2023/12/25/IMG_0001.xmp", true)};
        first.companions[0].source_deletion = DeletionOutcome::trashed;
        FileTransfer second;
        second.media_index = 1;
        second.media.source_path = "DCIM/IMG_0002.JPG";
        second.media.outcome = CopyResult::Outcome::read_failed;
        second.media.error = std::make_error_code(std::errc::io_error);
        report.files = {first, second};
        report.outcome = ScanOutcome::interrupted;

        CleanupEntry cleaned;
        cleaned.media = {Side::destination, 1};
        cleaned.deletion = DeletionOutcome::trashed;
        report.cleanup.entries = {cleaned};

        header.started = {2026, 11, 30, 14, 5, 9, 0};
        header.source = "Carte EOS_DIGITAL";
        header.destination = root;
        header.options.mode = TransferMode::move;
    }

    std::string text() const { return journal_text(header, plan, report, source, destination); }
};

} // namespace

TEST_CASE("le journal dit en tete la date, la source, la destination et le mode")
{
    const Fixture f;
    const auto text = f.text();
    CHECK(text.starts_with("TransfertPhoto " + std::string(version()) + " — journal du transfert\n"));
    CHECK(text.find("Début : 2026-11-30 14:05:09\n") != std::string::npos);
    CHECK(text.find("Source : Carte EOS_DIGITAL\n") != std::string::npos);
    CHECK(text.find("Destination : /photos\n") != std::string::npos);
    CHECK(text.find("Mode : déplacement · classement par date · copies relues\n") != std::string::npos);
    CHECK(text.find("Issue : interrompu\n") != std::string::npos);
}

TEST_CASE("le journal donne une ligne par fichier avec origine, destination et resultat")
{
    const Fixture f;
    const auto text = f.text();
    CHECK(text.find("  DCIM/IMG_0001.JPG → 2023/12/25/IMG_0001.JPG : copié, vérifié, original mis à la corbeille\n")
          != std::string::npos);
    CHECK(text.find("  DCIM/IMG_0001.xmp → 2023/12/25/IMG_0001.xmp : copié, vérifié, original mis à la corbeille\n")
          != std::string::npos);
    CHECK(text.find("  DCIM/IMG_0002.JPG → 2023/12/25/IMG_0002.JPG : échec : l'original n'a pas pu être lu (")
          != std::string::npos);
    CHECK(text.find("  destination : Divers/IMG_0009.JPG : mis à la corbeille\n") != std::string::npos);
}

TEST_CASE("le journal liste ce qui n'a pas ete transfere et fait le bilan")
{
    const Fixture f;
    const auto text = f.text();
    CHECK(text.find("  DCIM/IMG_0004.JPG : doublon, non transféré\n") != std::string::npos);
    CHECK(text.find("  DCIM/IMG_0005.JPG : écarté devant sa date invraisemblable\n") != std::string::npos);
    CHECK(text.find("  DCIM/IMG_0003.JPG : non tenté, le transfert s'est arrêté avant\n") != std::string::npos);
    CHECK(text.ends_with("\nBilan\n"
                         "  photos et vidéos transférées : 1\n"
                         "  accompagnants transférés : 1\n"
                         "  échecs : 1\n"
                         "  doublons non transférés : 1\n"
                         "  doublons supprimés au ménage : 1\n"
                         "  écartées pour leur date : 1\n"));
}

TEST_CASE("le mode copie a plat se dit tel quel")
{
    Fixture f;
    f.header.options = {TransferMode::copy, false, false, false};
    f.report.outcome = ScanOutcome::completed;
    const auto text = f.text();
    CHECK(text.find("Mode : copie · à plat\n") != std::string::npos);
    CHECK(text.find("Issue : complet\n") != std::string::npos);
}

TEST_CASE("le journal dit ce que sont devenues les ecartees des series")
{
    Fixture f;
    f.source.media.push_back(item("S/2.JPG", {"S/2.xmp"})); // 5
    f.source.media.push_back(item("S/3.JPG"));              // 6
    f.source.media.push_back(item("T/1.JPG"));              // 7
    f.source.media.push_back(item("U/2.JPG"));              // 8 : sa gardée, IMG_0002, a échoué
    f.plan.series = {{1, {0}, {5, 6}, 1}, {2, {}, {7}, 0}, {3, {1}, {8}, 0}};
    f.report.outcome = ScanOutcome::completed;

    // Laissées sur la source, sans corbeille demandée.
    auto text = f.text();
    CHECK(text.find("\nÉcartées des séries\n  S/2.JPG : série 1, laissée sur la source\n"
                    "  S/3.JPG : série 1, laissée sur la source\n"
                    "  T/1.JPG : série 2, laissée sur la source\n"
                    "  U/2.JPG : série 3, laissée sur la source\n")
          != std::string::npos);
    CHECK(text.ends_with("  écartées des séries : 4\n  écartées des séries retirées de la source : 0\n"));

    // À la corbeille : l'une part avec son .xmp, l'autre échoue, la série
    // sans photo gardée arrivée garde la sienne.
    f.header.options.trash_set_aside = true;
    const auto entry = [](std::size_t media, std::optional<std::size_t> companion, std::size_t series,
                          SetAsideEntry::Outcome outcome, DeletionOutcome deletion) {
        SetAsideEntry result;
        result.media_index = media;
        result.companion = companion;
        result.series = series;
        result.outcome = outcome;
        result.deletion = deletion;
        return result;
    };
    using enum SetAsideEntry::Outcome;
    f.report.set_aside = {entry(5, {}, 1, removed, DeletionOutcome::trashed),
                          entry(5, 0, 1, removed, DeletionOutcome::trashed),
                          entry(6, {}, 1, removed, DeletionOutcome::failed),
                          entry(7, {}, 2, series_unsafe, DeletionOutcome::failed),
                          entry(8, {}, 3, series_unsafe, DeletionOutcome::failed)};
    text = f.text();
    CHECK(text.find("Mode : déplacement · classement par date · copies relues · écartées des séries à la "
                    "corbeille\n")
          != std::string::npos);
    CHECK(text.find("\nÉcartées des séries\n  S/2.JPG : série 1, mis à la corbeille\n"
                    "  S/2.xmp : mis à la corbeille\n"
                    "  S/3.JPG : série 1, gardé : la suppression a échoué\n"
                    "  T/1.JPG : série 2, laissée sur la source, aucune photo de la série n'est gardée\n"
                    "  U/2.JPG : série 3, laissée sur la source, aucune photo gardée de la série n'est arrivée\n")
          != std::string::npos);
    CHECK(text.ends_with("  écartées des séries : 4\n  écartées des séries retirées de la source : 1\n"));

    // Arrêté avant d'y venir.
    f.report.set_aside.clear();
    f.report.outcome = ScanOutcome::interrupted;
    text = f.text();
    CHECK(text.find("  S/2.JPG : série 1, laissée sur la source, le transfert s'est arrêté avant\n")
          != std::string::npos);
}

TEST_CASE("chaque journal a son fichier, jamais ecrit par-dessus un autre")
{
    TempDir root;
    const Fixture f;
    std::error_code error;
    const auto first = write_journal(root.path() / "Journaux", f.header, "un", error);
    REQUIRE_FALSE(error);
    const auto second = write_journal(root.path() / "Journaux", f.header, "deux", error);
    REQUIRE_FALSE(error);
    CHECK(first == root.path() / "Journaux" / "2026-11-30 14-05-09.txt");
    CHECK(second == root.path() / "Journaux" / "2026-11-30 14-05-09 (2).txt");
    std::ifstream file(first, std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(file), {}) == "un");
}

#if defined(__linux__)
TEST_CASE("le dossier des journaux suit XDG_STATE_HOME")
{
    const char* saved = std::getenv("XDG_STATE_HOME");
    const std::optional<std::string> previous = saved ? std::optional<std::string>(saved) : std::nullopt;
    setenv("XDG_STATE_HOME", "/var/tmp/etat", 1);
    CHECK(journal_directory() == fs::path("/var/tmp/etat/transfertphoto"));
    unsetenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    CHECK(journal_directory() == fs::path(home != nullptr ? home : "/tmp") / ".local" / "state" / "transfertphoto");
    if (previous)
        setenv("XDG_STATE_HOME", previous->c_str(), 1);
}
#endif
