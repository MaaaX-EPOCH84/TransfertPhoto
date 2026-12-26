#include "core/patient_source.hpp"

#include "core/cleanup.hpp"
#include "core/directory_source.hpp"
#include "core/inventory.hpp"
#include "core/session.hpp"
#include "core/transfer.hpp"
#include "exif_samples.hpp"
#include "fake_deleter.hpp"
#include "fake_device.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.
//
// L'appareil est rebranché par on_waiting, appelé quand l'attente commence :
// tout se joue dans un seul fil, sans dépendre d'une horloge.

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace transfertphoto;
using test_support::FakeCatalog;
using test_support::FakeDeleter;
using test_support::FakeDevice;
using test_support::TempDir;
using test_support::write_file;

namespace {

constexpr PatienceTiming quick{1ms, 5ms};
constexpr std::size_t mebibyte = 1024 * 1024;

// Une photo de trois blocs de copie, dont le contenu dit de quelle version il
// s'agit.
std::string photo(char version, std::size_t size = 2 * mebibyte + 500)
{
    std::string bytes = "\xFF\xD8\xFF\xE0";
    bytes.append(size - bytes.size(), version);
    return bytes;
}

std::string content(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// Le contenu par chemin. Nommé à la construction : devant de simples accolades,
// GCC 11 hésite entre ce type et une copie de Phone.
using Files = std::map<std::string, std::string>;

// Un téléphone, et la source qui l'attend. À chaque attente, back() : par
// défaut, on rebranche.
struct Phone {
    std::shared_ptr<FakeDevice> device = std::make_shared<FakeDevice>();
    FakeCatalog catalog;
    std::unique_ptr<Source> raw;
    std::stop_source stop;
    std::function<void()> back = [this] { device->plugged = true; };
    std::vector<bool> waits;
    std::unique_ptr<PatientSource> source;

    explicit Phone(Files files)
    {
        device->info = {"serie-1", "Pixel de Zoé"};
        device->files = std::move(files);
        catalog.devices = {device};
        raw = catalog.open(device->info);
        source = std::make_unique<PatientSource>(
            *raw, stop.get_token(),
            [this](bool waiting) {
                waits.push_back(waiting);
                if (waiting)
                    back();
            },
            quick);
    }

    // Débranche une seule fois, à la lecture de cet endroit.
    void unplug_at(std::string path, std::uint64_t offset)
    {
        device->on_read = [this, path = std::move(path), offset, done = false](std::string_view read,
                                                                               std::uint64_t from) mutable {
            if (!done && read == path && from == offset) {
                done = true;
                device->plugged = false;
            }
        };
    }
};

std::string read_all(Source& source, const std::string& path, std::error_code& error)
{
    std::array<std::byte, 16> buffer{};
    const auto count = source.read_range(path, 0, buffer, error);
    std::string text;
    for (std::size_t i = 0; i < count; ++i)
        text.push_back(static_cast<char>(buffer[i]));
    return text;
}

// Un déplacement de tout le téléphone vers un dossier vide, à plat.
struct Move {
    Phone phone;
    TempDir library_root;
    DirectorySource library{library_root.path()};
    Inventory inventory;
    TransferPlan plan;
    TransferOptions options;
    FakeDeleter deleter;
    TransferProgress last;
    bool overflowed = false;

    explicit Move(Files files) : phone(std::move(files))
    {
        inventory = take_inventory(*phone.raw, {});
        options.mode = TransferMode::move;
        for (std::size_t i = 0; i < inventory.media.size(); ++i) {
            const auto& item = inventory.media[i];
            FileOperation operation;
            operation.media_index = i;
            operation.name = item.entry.relative_path;
            plan.bytes_to_write += item.entry.size;
            for (const auto& companion : item.companions) {
                operation.companion_names.push_back(companion.entry.relative_path);
                plan.bytes_to_write += companion.entry.size;
            }
            plan.operations.push_back(operation);
        }
    }

    TransferReport run()
    {
        return run_transfer({*phone.source, inventory, library, Inventory{}, library_root.path(), plan, options,
                             deleter, true},
                            phone.stop.get_token(), [this](const TransferProgress& progress) {
                                last = progress;
                                overflowed = overflowed || progress.bytes_done > progress.bytes_total;
                            });
    }

    // Aucun fichier en trop, temporaire surtout.
    std::vector<std::string> arrived() const
    {
        std::vector<std::string> names;
        for (const auto& entry : fs::directory_iterator(library_root.path()))
            names.push_back(entry.path().filename().string());
        std::ranges::sort(names);
        return names;
    }
};

using Names = std::vector<std::string>;

// Une source dont le montage tarde à disparaître : ses lectures échouent, mais
// elle se dit encore là pendant quelques regards.
class LingeringSource final : public Source {
public:
    bool failing = false;
    int looks_left = 0;
    mutable int looks = 0;
    std::error_code failure = std::make_error_code(std::errc::io_error);

    std::string display_name() const override { return "montage"; }
    bool is_available() const override
    {
        ++looks;
        return !failing || looks <= looks_left;
    }
    ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token) override
    {
        on_entry({"a.jpg", 1, {}, false});
        if (failing)
            return {ScanOutcome::completed, {{"DCIM", failure}}};
        on_entry({"b.jpg", 1, {}, false});
        return {};
    }
    std::size_t read_range(std::string_view, std::uint64_t, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        error = failing ? failure : std::error_code();
        return failing ? 0 : buffer.size();
    }
};

} // namespace

TEST_CASE("attente : une lecture se bloque jusqu'au retour, puis rend les octets demandes")
{
    Phone phone(Files{{"a.jpg", "abc"}});
    phone.device->plugged = false;
    std::error_code error;
    CHECK(read_all(*phone.source, "a.jpg", error) == "abc");
    CHECK_FALSE(error);
    CHECK(phone.waits == std::vector<bool>{true, false});
    CHECK(phone.source->return_count() == 1);

    // Présent, il ne fait attendre personne.
    CHECK(read_all(*phone.source, "a.jpg", error) == "abc");
    CHECK(phone.source->return_count() == 1);
    CHECK(phone.source->display_name() == "Pixel de Zoé");
    CHECK_FALSE(phone.source->has_trash());
    CHECK_FALSE(phone.source->local_path("a.jpg"));
}

TEST_CASE("attente : un fichier ouvert avant une absence est rouvert apres, meme si un autre l'a remarquee")
{
    // Comme sous GVFS : ce qui a été ouvert avant le débranchement ne se lit
    // plus jamais, même l'appareil revenu.
    class Remounted final : public Source {
    public:
        bool plugged = true;
        int mount = 1;
        std::string display_name() const override { return "téléphone"; }
        bool is_available() const override { return plugged; }
        ScanResult scan(const std::function<void(const SourceEntry&)>&, std::stop_token) override { return {}; }
        std::size_t read_range(std::string_view path, std::uint64_t offset, std::span<std::byte> buffer,
                               std::error_code& error) override
        {
            return open_file(path)->read(offset, buffer, error);
        }
        std::unique_ptr<SourceFile> open_file(std::string_view) override { return std::make_unique<File>(*this); }

    private:
        class File final : public SourceFile {
        public:
            explicit File(Remounted& owner) : owner_(owner), mount_(owner.mount) {}
            std::size_t read(std::uint64_t, std::span<std::byte> buffer, std::error_code& error) override
            {
                error = owner_.plugged && mount_ == owner_.mount ? std::error_code()
                                                                 : std::make_error_code(std::errc::io_error);
                return error ? 0 : buffer.size();
            }

        private:
            Remounted& owner_;
            int mount_;
        };
    };

    Remounted phone;
    std::stop_source stop;
    PatientSource patient(
        phone, stop.get_token(),
        [&](bool waiting) {
            if (waiting) {
                ++phone.mount;
                phone.plugged = true;
            }
        },
        quick);
    const auto first = patient.open_file("a.jpg");
    const auto second = patient.open_file("b.jpg");
    std::byte byte{};
    std::error_code error;
    CHECK(first->read(0, std::span(&byte, 1), error) == 1);
    CHECK(second->read(0, std::span(&byte, 1), error) == 1);
    phone.plugged = false;
    CHECK(first->read(0, std::span(&byte, 1), error) == 1);
    CHECK(patient.return_count() == 1);
    CHECK(second->read(0, std::span(&byte, 1), error) == 1);
    CHECK_FALSE(error);
    CHECK(patient.return_count() == 1);
}

TEST_CASE("attente : abandonnee, la source se dit absente")
{
    Phone phone(Files{{"a.jpg", "abc"}});
    phone.device->plugged = false;
    phone.back = [&] { phone.stop.request_stop(); };
    std::error_code error;
    CHECK(read_all(*phone.source, "a.jpg", error).empty());
    CHECK(error == std::errc::no_such_device);
    CHECK_FALSE(phone.source->is_available());
    CHECK(phone.source->scan([](const SourceEntry&) {}, {}).outcome == ScanOutcome::source_unavailable);
    CHECK(phone.source->remove_permanently("a.jpg") == std::errc::no_such_device);
    // Une seule attente annoncée, jamais de retour.
    CHECK(phone.waits == std::vector<bool>{true});
    CHECK(phone.source->return_count() == 0);
}

TEST_CASE("attente : un arret demande d'un autre fil la reveille aussitot")
{
    Phone phone(Files{{"a.jpg", "abc"}});
    phone.device->plugged = false;
    std::stop_source stop;
    PatientSource source(*phone.raw, stop.get_token(), {}, {1h, 1h});
    std::jthread other([&] {
        std::this_thread::sleep_for(20ms);
        stop.request_stop();
    });
    CHECK_FALSE(source.is_available());
}

TEST_CASE("attente : demander si la source est la l'attend aussi")
{
    Phone phone(Files{});
    phone.device->plugged = false;
    CHECK(phone.source->is_available());
    CHECK(phone.source->return_count() == 1);
}

TEST_CASE("attente : un parcours interrompu recommence, sans rien donner deux fois")
{
    Phone phone(Files{{"a.jpg", "a"}, {"b.jpg", "b"}, {"c.jpg", "c"}});
    Names given;
    phone.back = [&] {
        phone.device->files["d.jpg"] = "d";
        phone.device->plugged = true;
    };
    const auto result = phone.source->scan(
        [&](const SourceEntry& entry) {
            given.push_back(entry.relative_path);
            if (entry.relative_path == "b.jpg")
                phone.device->plugged = false;
        },
        {});
    CHECK(result.outcome == ScanOutcome::completed);
    CHECK(given == Names{"a.jpg", "b.jpg", "c.jpg", "d.jpg"});
}

TEST_CASE("attente : une lecture ratee juste avant que le montage disparaisse n'est pas une erreur")
{
    LingeringSource mount;
    mount.failing = true;
    mount.looks_left = 3;
    PatientSource source(mount, {}, [&](bool waiting) { mount.failing = waiting ? false : mount.failing; }, quick);
    SECTION("a la lecture")
    {
        std::error_code error;
        CHECK(read_all(source, "a.jpg", error).size() == 16);
        CHECK_FALSE(error);
    }
    SECTION("au parcours")
    {
        Names given;
        const auto result =
            source.scan([&](const SourceEntry& entry) { given.push_back(entry.relative_path); }, {});
        CHECK(result.outcome == ScanOutcome::completed);
        CHECK(result.errors.empty());
        CHECK(given == Names{"a.jpg", "b.jpg"});
    }
    CHECK(source.return_count() == 1);
}

TEST_CASE("attente : une vraie erreur de lecture se rend telle quelle, et ne fait patienter qu'une fois")
{
    LingeringSource mount;
    mount.failing = true;
    mount.looks_left = 1000;
    bool waited = false;
    PatientSource source(mount, {}, [&](bool) { waited = true; }, quick);
    std::error_code error;
    CHECK(read_all(source, "a.jpg", error).empty());
    CHECK(error == std::errc::io_error);
    const int first = mount.looks;
    CHECK(first > 1);
    CHECK(read_all(source, "b.jpg", error).empty());
    CHECK(error == std::errc::io_error);
    CHECK(mount.looks == first + 1);
    CHECK_FALSE(waited);

    // Une lecture réussie rend la patience.
    mount.failing = false;
    CHECK(read_all(source, "c.jpg", error).size() == 16);
    mount.failing = true;
    mount.looks = 0;
    CHECK(read_all(source, "d.jpg", error).empty());
    CHECK(mount.looks == first);
}

TEST_CASE("attente : une suppression coupee ne se refait pas d'elle-meme")
{
    Phone phone(Files{{"a.jpg", "abc"}});
    phone.device->plugged = false;
    CHECK(phone.source->remove_permanently("a.jpg") == std::errc::no_such_device);
    CHECK(phone.source->return_count() == 1);
    CHECK(phone.device->files.size() == 1);
    CHECK_FALSE(phone.source->remove_permanently("a.jpg"));
    CHECK(phone.device->files.empty());

    phone.device->can_delete = false;
    CHECK(phone.source->remove_permanently("a.jpg") == std::errc::operation_not_supported);
}

TEST_CASE("attente : debranche en pleine copie, le deplacement reprend et finit")
{
    Move move(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('b')}, {"b.xmp", "<x/>"}});
    move.phone.unplug_at("b.jpg", mebibyte);
    const auto report = move.run();
    CHECK(report.outcome == ScanOutcome::completed);
    CHECK(report.failures().empty());
    REQUIRE(report.files.size() == 2);
    CHECK(report.files[1].media.verified);
    CHECK(report.files[1].media.source_deletion == DeletionOutcome::deleted);
    CHECK(move.arrived() == Names{"a.jpg", "b.jpg", "b.xmp"});
    CHECK(content(move.library_root.path() / "b.jpg") == photo('b'));
    CHECK(move.phone.device->files.empty());
    CHECK(move.phone.waits == std::vector<bool>{true, false});
    // Ce qui a été relu ne se compte pas deux fois.
    CHECK_FALSE(move.overflowed);
    CHECK(move.last.bytes_done == move.last.bytes_total);
}

TEST_CASE("attente : une photo changee pendant l'absence n'arrive jamais moitie l'une, moitie l'autre")
{
    // Coupée au milieu, ou à la vérification de la fin : la taille, elle, est
    // restée la même.
    for (const std::uint64_t offset : {std::uint64_t{mebibyte}, std::uint64_t{photo('a').size()}}) {
        Move move(Files{{"a.jpg", photo('a')}});
        move.phone.unplug_at("a.jpg", offset);
        move.phone.back = [&] {
            move.phone.device->files["a.jpg"] = photo('z');
            move.phone.device->plugged = true;
        };
        const auto report = move.run();
        CHECK(report.failures().empty());
        CHECK(content(move.library_root.path() / "a.jpg") == photo('z'));
        CHECK(move.arrived() == Names{"a.jpg"});
    }
}

TEST_CASE("attente : abandonnee pendant la copie, rien ne reste d'inacheve et rien n'est supprime")
{
    Move move(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('b')}});
    move.phone.unplug_at("b.jpg", mebibyte);
    move.phone.back = [&] { move.phone.stop.request_stop(); };
    const auto report = move.run();
    CHECK(report.outcome == ScanOutcome::source_unavailable);
    CHECK(move.arrived() == Names{"a.jpg"});
    CHECK(move.phone.device->files.size() == 1);
    CHECK(move.phone.device->files.contains("b.jpg"));
}

TEST_CASE("attente : debranche a la suppression, l'original ne part que s'il est encore celui de la copie")
{
    Move move(Files{{"a.jpg", photo('a')}});
    auto& device = *move.phone.device;
    int removals = 0;
    device.on_remove = [&](std::string_view) {
        if (++removals == 1)
            device.plugged = false;
    };
    SECTION("inchange, il est supprime au retour")
    {
        const auto report = move.run();
        CHECK(report.files.at(0).media.source_deletion == DeletionOutcome::deleted);
        CHECK(device.files.empty());
        CHECK(removals == 2);
    }
    SECTION("change, il est garde")
    {
        move.phone.back = [&] {
            device.files["a.jpg"] = photo('z');
            device.plugged = true;
        };
        const auto report = move.run();
        CHECK(report.files.at(0).succeeded());
        CHECK(report.files.at(0).media.source_deletion == DeletionOutcome::unconfirmed);
        CHECK(device.files.at("a.jpg") == photo('z'));
        CHECK(removals == 1);
    }
    SECTION("deja supprime quand le lien a ete coupe, il compte comme supprime")
    {
        move.phone.back = [&] {
            device.files.clear();
            device.plugged = true;
        };
        const auto report = move.run();
        CHECK(report.files.at(0).media.source_deletion == DeletionOutcome::deleted);
        CHECK_FALSE(report.files.at(0).media.deletion_error);
        CHECK(removals == 1);
    }
    SECTION("abandonne, il est garde et l'echec se dit")
    {
        move.phone.back = [&] { move.phone.stop.request_stop(); };
        const auto report = move.run();
        CHECK(report.files.at(0).media.source_deletion == DeletionOutcome::failed);
        CHECK(report.files.at(0).media.deletion_error == std::errc::no_such_device);
        CHECK(device.files.size() == 1);
    }
}

TEST_CASE("attente : debranche entre la photo et son accompagnant, la photo se recompare a sa copie")
{
    for (const bool changed : {false, true}) {
        Move move(Files{{"a.jpg", photo('a')}, {"a.xmp", "<x/>"}});
        auto& device = *move.phone.device;
        move.phone.unplug_at("a.xmp", 0);
        move.phone.back = [&] {
            if (changed)
                device.files["a.jpg"] = photo('z');
            device.plugged = true;
        };
        const auto report = move.run();
        REQUIRE(report.files.size() == 1);
        CHECK(report.files[0].succeeded());
        CHECK(report.files[0].media.source_deletion
              == (changed ? DeletionOutcome::unconfirmed : DeletionOutcome::deleted));
        CHECK(report.files[0].companions.at(0).source_deletion == DeletionOutcome::deleted);
        CHECK(device.files.size() == (changed ? 1u : 0u));
        CHECK(content(move.library_root.path() / "a.jpg") == photo('a'));
    }
}

TEST_CASE("attente : une photo ecartee n'est pas supprimee si la carte a change entre-temps")
{
    for (const bool other_card : {false, true}) {
        Move move(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('b')}, {"b.xmp", "<x/>"}});
        auto& device = *move.phone.device;
        move.plan.operations.pop_back();
        SeriesTrim trim;
        trim.number = 1;
        trim.kept = {0};
        trim.set_aside = {1};
        move.plan.series = {trim};
        move.options.trash_set_aside = true;
        int removals = 0;
        device.on_remove = [&](std::string_view path) {
            if (path == "b.jpg" && ++removals == 1)
                device.plugged = false;
        };
        move.phone.back = [&] {
            if (other_card)
                device.files["b.jpg"] = photo('y', 5000);
            device.plugged = true;
        };
        const auto report = move.run();
        REQUIRE(report.set_aside.size() == 2);
        CHECK(report.set_aside[0].deletion
              == (other_card ? DeletionOutcome::unconfirmed : DeletionOutcome::deleted));
        CHECK(report.set_aside[1].outcome
              == (other_card ? SetAsideEntry::Outcome::carrier_kept : SetAsideEntry::Outcome::removed));
        CHECK(device.files.size() == (other_card ? 2u : 0u));
    }
}

TEST_CASE("une photo ecartee dont la taille a change depuis l'analyse est gardee sur l'appareil")
{
    Move move(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('b')}});
    move.plan.operations.pop_back();
    SeriesTrim trim;
    trim.number = 1;
    trim.kept = {0};
    trim.set_aside = {1};
    move.plan.series = {trim};
    move.options.trash_set_aside = true;
    for (const std::size_t size : {std::size_t{5000}, photo('b').size() + 1}) {
        move.phone.device->files = {{"a.jpg", photo('a')}, {"b.jpg", photo('y', size)}};
        const auto report = move.run();
        REQUIRE(report.set_aside.size() == 1);
        CHECK(report.set_aside[0].deletion == DeletionOutcome::unconfirmed);
        CHECK(move.phone.device->files.contains("b.jpg"));
        fs::remove(move.library_root.path() / "a.jpg");
    }
}

TEST_CASE("attente : au menage, une comparaison coupee reprend au debut")
{
    for (const bool changed : {false, true}) {
        Phone phone(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('a')}});
        const auto inventory = take_inventory(*phone.raw, {});
        phone.unplug_at("b.jpg", 2 * mebibyte);
        phone.back = [&] {
            // Seul le début change : la suite de la comparaison ne le verrait pas.
            if (changed)
                phone.device->files["b.jpg"][100] = 'z';
            phone.device->plugged = true;
        };
        DuplicatePlan plan;
        plan.deletions = {{{Side::source, 1}, {Side::source, 0}}};
        FakeDeleter deleter;
        const auto report =
            clean_duplicates(*phone.source, inventory, *phone.source, Inventory{}, plan, deleter, true, {});
        REQUIRE(report.entries.size() == 1);
        CHECK(report.entries[0].outcome
              == (changed ? CleanupEntry::Outcome::not_identical : CleanupEntry::Outcome::removed));
        CHECK(phone.device->files.size() == (changed ? 2u : 1u));
    }
}

TEST_CASE("attente : au menage, un doublon change pendant sa suppression est garde")
{
    Phone phone(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('a')}});
    const auto inventory = take_inventory(*phone.raw, {});
    int removals = 0;
    phone.device->on_remove = [&](std::string_view) {
        if (++removals == 1)
            phone.device->plugged = false;
    };
    phone.back = [&] {
        phone.device->files["b.jpg"] = photo('z');
        phone.device->plugged = true;
    };
    DuplicatePlan plan;
    plan.deletions = {{{Side::source, 1}, {Side::source, 0}}};
    FakeDeleter deleter;
    const auto report =
        clean_duplicates(*phone.source, inventory, *phone.source, Inventory{}, plan, deleter, true, {});
    REQUIRE(report.entries.size() == 1);
    CHECK(report.entries[0].deletion == DeletionOutcome::unconfirmed);
    CHECK(report.removed_media().empty());
    CHECK(phone.device->files.size() == 2);
}

TEST_CASE("attente : abandonnee pendant le menage, c'est la source qui manque")
{
    Move move(Files{{"a.jpg", photo('a')}, {"b.jpg", photo('a')}});
    move.plan.duplicates.deletions = {{{Side::source, 1}, {Side::source, 0}}, {{Side::source, 0}, {Side::source, 1}}};
    move.phone.unplug_at("b.jpg", mebibyte);
    move.phone.back = [&] { move.phone.stop.request_stop(); };
    const auto report = move.run();
    CHECK(report.outcome == ScanOutcome::source_unavailable);
    CHECK(report.files.empty());
    CHECK(move.phone.device->files.size() == 2);
}

TEST_CASE("attente : l'analyse d'un telephone absent commence a son arrivee, et survit a chaque coupure")
{
    const auto dated = [](const std::string& date) {
        const auto jpeg = test_support::jpeg_with_capture_date(date);
        std::string bytes(jpeg.begin(), jpeg.end());
        bytes.append(100 * 1024, 'Z');
        return bytes;
    };
    Phone phone(Files{{"a.jpg", dated("2023:12:25 18:04:00")}, {"b.jpg", dated("2023:12:25 18:04:00")}});
    TempDir library_root;
    DirectorySource library(library_root.path());
    const LocalDateTime now{2030, 1, 1, 0, 0, 0, 0};

    // Une coupure toutes les deux lectures : débuts des fichiers, empreintes.
    phone.device->plugged = false;
    int reads = 0;
    phone.device->on_read = [&](std::string_view, std::uint64_t) {
        if (++reads % 2 == 0)
            phone.device->plugged = false;
    };
    const auto analysis = analyse(*phone.source, library, library_root.path(), now, {});
    CHECK(analysis.outcome == ScanOutcome::completed);
    CHECK(phone.source->return_count() > 2);
    REQUIRE(analysis.source.media.size() == 2);
    CHECK(analysis.source.anomaly_count() == 0);
    CHECK(analysis.source_dating.errors.empty());
    CHECK(analysis.source_dating.media[1].retained().origin == DateOrigin::metadata);
    REQUIRE(analysis.duplicates.groups.size() == 1);
    CHECK(analysis.duplicates.groups[0].members.size() == 2);
}

TEST_CASE("attente : l'analyse abandonnee dit que la source manque")
{
    Phone phone(Files{{"a.jpg", photo('a')}});
    phone.back = [&] { phone.stop.request_stop(); };
    TempDir library_root;
    DirectorySource library(library_root.path());
    SECTION("absente au depart") { phone.device->plugged = false; }
    SECTION("perdue en route") { phone.unplug_at("a.jpg", 0); }
    const auto analysis =
        analyse(*phone.source, library, library_root.path(), {2030, 1, 1, 0, 0, 0, 0}, phone.stop.get_token());
    CHECK(analysis.outcome == ScanOutcome::source_unavailable);
    CHECK_FALSE(analysis.destination_lost);
}
