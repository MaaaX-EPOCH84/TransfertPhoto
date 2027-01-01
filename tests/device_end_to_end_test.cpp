// Le transfert de bout en bout depuis un téléphone simulé, tel que la fenêtre
// le mène : l'appareil à objets de WPD et d'ImageCaptureCore, la source qui
// l'attend, l'analyse, les réponses, le transfert, le journal. Seuls
// l'appareil et la corbeille sont faux.
//
// Aucun appareil réel n'a servi ici. Ce que fait un iPhone qui convertit ses
// photos est écrit d'après ce qu'en disent ses utilisateurs.

#include "core/device_reading.hpp"
#include "core/directory_source.hpp"
#include "core/object_source.hpp"
#include "core/patient_source.hpp"
#include "core/session.hpp"
#include "colours.hpp"
#include "exif_samples.hpp"
#include "fake_deleter.hpp"
#include "fake_objects.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace transfertphoto;
using test_support::FakeDeleter;
using test_support::FakeObjectConnector;
using test_support::FakeObjectDevice;
using test_support::TempDir;
using test_support::write_file;

namespace {

using Names = std::vector<std::string>;

// Plus d'un bloc de copie : un débranchement peut tomber au milieu.
std::string photo(const std::string& date, char filler = 'Z')
{
    const auto jpeg = test_support::jpeg_with_capture_date(date);
    std::string bytes(jpeg.begin(), jpeg.end());
    bytes.append(1500 * 1024, filler);
    return bytes;
}

std::string content(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// Un téléphone, une bibliothèque, et la fenêtre entre les deux.
struct Desk {
    std::shared_ptr<FakeObjectDevice> phone = std::make_shared<FakeObjectDevice>();
    ObjectSource raw{std::make_unique<FakeObjectConnector>(phone), "Téléphone de Zoé"};
    TempDir library_root;
    TempDir journals;
    DirectorySource library{library_root.path()};
    FakeDeleter deleter;
    std::stop_source stop;
    // Ce qu'on fait quand la fenêtre se met à attendre : par défaut, rebrancher.
    std::function<void()> back = [this] { phone->plug(); };
    int waits = 0;

    TransferOptions options;
    DuplicateAnswers answers;
    bool confirmed = true; // la double confirmation

    std::optional<TransferSession> session;
    TransferPlan plan;
    TransferRun run;

    Desk() { options.mode = TransferMode::move; }

    // La fenêtre attend l'appareil à l'analyse, puis de nouveau au transfert.
    template <typename Work>
    void patiently(Work work)
    {
        PatientSource patient(
            raw, stop.get_token(),
            [this](bool waiting) {
                if (!waiting)
                    return;
                ++waits;
                back();
            },
            {1ms, 5ms});
        work(patient);
    }

    void analyse()
    {
        patiently([this](Source& source) {
            session.emplace(transfertphoto::analyse(source, library, library_root.path(),
                                                    LocalDateTime{2030, 1, 1, 0, 0, 0, 0}, stop.get_token()));
        });
    }

    void transfer()
    {
        session->options() = options;
        session->duplicate_answers() = answers;
        plan = session->plan();
        REQUIRE(plan.ready());
        patiently([this](Source& source) {
            run = carry_out(*session, plan, source, library, library_root.path(), raw.display_name(),
                            LocalDateTime{2030, 1, 1, 14, 5, 9, 0}, journals.path(), deleter, confirmed,
                            stop.get_token());
        });
        REQUIRE_FALSE(run.journal_error);
    }

    void analyse_and_transfer()
    {
        analyse();
        REQUIRE(session->analysis().outcome == ScanOutcome::completed);
        transfer();
    }

    // Débranche une fois, à la n-ième lecture de ce fichier.
    void unplug_at(std::string path, int nth)
    {
        phone->on_read = [this, path = std::move(path), nth](const std::string& read) mutable {
            if (read == path && --nth == 0)
                phone->unplug();
        };
    }

    [[nodiscard]] Names on_phone() const
    {
        Names paths;
        for (const auto& object : phone->objects)
            if (object && !object->folder)
                paths.push_back(object->path);
        std::ranges::sort(paths);
        return paths;
    }

    // Tout ce qui est en destination, temporaires compris.
    [[nodiscard]] Names in_library() const
    {
        Names paths;
        for (const auto& entry : fs::recursive_directory_iterator(library_root.path()))
            if (entry.is_regular_file())
                paths.push_back(entry.path().lexically_relative(library_root.path()).generic_string());
        std::ranges::sort(paths);
        return paths;
    }

    [[nodiscard]] std::string arrived(const std::string& path) const { return content(library_root.path() / path); }
    [[nodiscard]] bool journal_says(const std::string& text) const
    {
        return content(run.journal).find(text) != std::string::npos;
    }
};

const std::string camera = "Mémoire interne/DCIM/Camera/";
const std::string christmas = photo("2023:12:25 18:04:00");
const std::string evening = photo("2023:12:25 20:30:00");
const std::string january = photo("2024:01:02 09:00:00");

// Un téléphone Android ordinaire, avec une carte mémoire.
struct Android : Desk {
    Android()
    {
        const auto storage = phone->folder(0, "Mémoire interne");
        const auto folder = phone->folder(phone->folder(storage, "DCIM"), "Camera");
        phone->file(folder, "IMG_0001.JPG", christmas);
        phone->file(folder, "IMG_0001.xmp", "<x/>");
        phone->file(folder, "IMG_0002.JPG", evening);
        phone->file(folder, "notes.txt", "rien à voir");
        phone->file(phone->folder(storage, "Music"), "chanson.mp3", "la la");
        const auto card = phone->folder(0, "Carte SD");
        phone->file(phone->folder(card, "DCIM"), "IMG_0003.JPG", january);
    }
};

const Names everything_arrived{"2023/12/25/IMG_0001.JPG", "2023/12/25/IMG_0001.xmp", "2023/12/25/IMG_0002.JPG",
                               "2024/01/02/IMG_0003.JPG"};
const Names nothing_moved{"Carte SD/DCIM/IMG_0003.JPG", camera + "IMG_0001.JPG", camera + "IMG_0001.xmp",
                          camera + "IMG_0002.JPG",      camera + "notes.txt",    "Mémoire interne/Music/chanson.mp3"};
const Names only_the_rest{camera + "notes.txt", "Mémoire interne/Music/chanson.mp3"};

// Un iPhone et sa photo HEIC, dont il peut donner une copie JPEG.
struct Iphone : Desk {
    const std::string original = [] {
        const auto bytes = test_support::data_sample("heif_plain.heic");
        return std::string(bytes.begin(), bytes.end());
    }();
    const std::string converted = photo("2023:12:25 18:04:00", 'J');

    Iphone()
    {
        phone->apple = true;
        phone->automatic = true;
        const auto folder = phone->folder(phone->folder(phone->folder(0, "Internal Storage"), "DCIM"), "100APPLE");
        const auto rank = phone->file(folder, "IMG_0001.HEIC", original);
        phone->objects[rank]->conversion = {"IMG_0001.JPG", converted, {}};
    }
    test_support::FakeConversion& conversion() { return *phone->objects.back()->conversion; }
};

const Names heic_on_phone{"Internal Storage/DCIM/100APPLE/IMG_0001.HEIC"};

} // namespace

TEST_CASE("d'un telephone vers une bibliotheque, en copie")
{
    Android desk;
    desk.options.mode = TransferMode::copy;
    desk.analyse_and_transfer();

    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.arrived("2023/12/25/IMG_0001.JPG") == christmas);
    CHECK(desk.arrived("2024/01/02/IMG_0003.JPG") == january);
    CHECK(desk.on_phone() == nothing_moved);
    CHECK(desk.waits == 0);
    CHECK_FALSE(desk.raw.may_convert_photos());
    CHECK(desk.journal_says("Source : Téléphone de Zoé\n"));
    CHECK(desk.journal_says("  " + camera + "IMG_0001.JPG → 2023/12/25/IMG_0001.JPG : copié\n"));
}

TEST_CASE("d'un telephone vers une bibliotheque, en deplacement")
{
    Android desk;
    desk.analyse_and_transfer();

    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.on_phone() == only_the_rest);
    // La corbeille de la machine n'a rien à voir avec un téléphone.
    CHECK(desk.deleter.trashed.empty());
    CHECK(desk.deleter.removed.empty());
    CHECK(desk.journal_says(" : copié, vérifié, original supprimé définitivement\n"));
}

TEST_CASE("sans la double confirmation, un telephone garde tout, et le journal le dit")
{
    Android desk;
    desk.confirmed = false;
    desk.analyse_and_transfer();
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.on_phone() == nothing_moved);
    CHECK(desk.journal_says("original gardé : pas de corbeille, suppression définitive non confirmée\n"));
}

TEST_CASE("un telephone debranche a chaque etape finit quand meme son deplacement")
{
    Android desk;
    // Absent au départ, puis débranché pendant l'analyse, entre l'analyse et
    // le transfert, et au milieu d'une copie. L'analyse ne lit chaque photo
    // qu'une fois, la copie par blocs.
    desk.phone->unplug();
    desk.unplug_at(camera + "IMG_0002.JPG", 1);
    desk.analyse();
    REQUIRE(desk.session->analysis().outcome == ScanOutcome::completed);
    CHECK(desk.waits == 2);
    CHECK(desk.session->analysis().source.anomaly_count() == 0);

    desk.phone->unplug();
    desk.unplug_at("Carte SD/DCIM/IMG_0003.JPG", 2);
    desk.transfer();
    CHECK(desk.waits == 4);
    CHECK(desk.run.report.outcome == ScanOutcome::completed);
    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.arrived("2024/01/02/IMG_0003.JPG") == january);
    CHECK(desk.on_phone() == only_the_rest);
}

TEST_CASE("un transfert abandonne se finit a la relance, sans rien copier deux fois")
{
    Android desk;
    desk.analyse();
    // Les photos se suivent dans l'ordre des chemins : la carte d'abord.
    desk.unplug_at(camera + "IMG_0002.JPG", 2);
    desk.back = [&] { desk.stop.request_stop(); };
    desk.transfer();
    CHECK(desk.run.report.outcome != ScanOutcome::completed);
    CHECK(desk.in_library()
          == Names{"2023/12/25/IMG_0001.JPG", "2023/12/25/IMG_0001.xmp", "2024/01/02/IMG_0003.JPG"});
    CHECK(desk.on_phone()
          == Names{camera + "IMG_0002.JPG", camera + "notes.txt", "Mémoire interne/Music/chanson.mp3"});
    CHECK(desk.journal_says("Issue : source perdue en cours de route\n"));

    desk.phone->on_read = {};
    desk.phone->plug();
    desk.stop = {};
    desk.analyse_and_transfer();
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.on_phone() == only_the_rest);
}

TEST_CASE("un telephone qui refuse de supprimer garde ses photos, copiees, et la relance les reconnait")
{
    Android desk;
    desk.phone->can_delete = false;
    desk.analyse_and_transfer();
    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.on_phone() == nothing_moved);
    CHECK(desk.journal_says("copié, vérifié, original gardé : suppression impossible sur cet appareil\n"));
    CHECK(desk.journal_says("  échecs : 0\n"));

    // Même en demandant de supprimer ce qui est déjà arrivé, rien ne se perd.
    desk.answers.all_between = BetweenChoice::skip_and_delete_source;
    desk.analyse_and_transfer();
    CHECK(desk.session->duplicates().groups.size() == 3);
    CHECK(desk.plan.operations.empty());
    REQUIRE_FALSE(desk.run.report.cleanup.entries.empty());
    for (const auto& entry : desk.run.report.cleanup.entries)
        if (entry.outcome == CleanupEntry::Outcome::removed)
            CHECK(entry.deletion == DeletionOutcome::unsupported);
    CHECK(desk.in_library() == everything_arrived);
    CHECK(desk.on_phone() == nothing_moved);
}

TEST_CASE("les doublons d'un telephone se reduisent a un, compares avant d'etre supprimes")
{
    Android desk;
    desk.phone->file(desk.phone->folder(0, "WhatsApp"), "ailleurs.jpg", "hors de DCIM");
    for (std::size_t i = 0; i < desk.phone->objects.size(); ++i)
        if (desk.phone->objects[i]->name == "Camera") {
            desk.phone->file(i, "IMG_0002 (1).JPG", evening);
            break;
        }
    desk.answers.all_within_source = WithinSourceChoice::transfer_one_delete_others;
    desk.analyse_and_transfer();
    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library().size() == everything_arrived.size());
    CHECK(desk.on_phone() == Names{camera + "notes.txt", "Mémoire interne/Music/chanson.mp3", "WhatsApp/ailleurs.jpg"});
}

TEST_CASE("un iPhone qui garde ses originaux les donne tels quels, et le doublon se reconnait")
{
    Iphone desk;
    desk.phone->automatic = false;
    write_file(desk.library_root.path() / "2023/12/25/IMG_0001.HEIC", desk.original);
    desk.analyse();
    CHECK(desk.session->duplicates().groups.size() == 1);
    // Son réglage ne se lit pas d'ici : on prévient quand même.
    desk.patiently([](Source& source) {
        CHECK(source.may_convert_photos());
        CHECK(HeadCacheSource(source).may_convert_photos());
    });
}

// La limite que la fenêtre annonce : rien, dans ce qu'on reçoit, ne dit que
// l'iPhone a converti.
TEST_CASE("un iPhone qui convertit donne un JPEG que rien ne distingue d'un autre")
{
    Iphone desk;
    write_file(desk.library_root.path() / "2023/12/25/IMG_0001.HEIC", desk.original);
    desk.analyse_and_transfer();

    CHECK(desk.session->analysis().source.anomaly_count() == 0);
    CHECK(desk.session->duplicates().groups.empty());
    CHECK(desk.run.report.failures().empty());
    CHECK(desk.in_library() == Names{"2023/12/25/IMG_0001.HEIC", "2023/12/25/IMG_0001.JPG"});
    CHECK(desk.arrived("2023/12/25/IMG_0001.JPG") == desk.converted);
    // C'est bien l'original qui est parti : d'où l'avertissement d'avant la
    // suppression.
    CHECK(desk.on_phone().empty());
}

TEST_CASE("un iPhone qui convertit sans changer le nom se voit a la signature")
{
    Iphone desk;
    desk.options.mode = TransferMode::copy;
    desk.conversion().name = "IMG_0001.HEIC";
    desk.analyse();
    const auto& media = desk.session->analysis().source.media;
    REQUIRE(media.size() == 1);
    CHECK(media[0].signature.verdict == SignatureVerdict::mismatch);
    CHECK(desk.session->analysis().source.anomaly_count() == 1);
}

TEST_CASE("un iPhone qui annonce une autre taille que celle qu'il envoie ne perd rien")
{
    Iphone desk;
    SECTION("aucune") { desk.conversion().announced = 0; }
    SECTION("trop petite") { desk.conversion().announced = desk.original.size(); }
    SECTION("trop grande") { desk.conversion().announced = desk.converted.size() + 1; }
    desk.analyse_and_transfer();
    REQUIRE(desk.run.report.files.size() == 1);
    CHECK(desk.run.report.files[0].media.outcome == CopyResult::Outcome::changed);
    CHECK(desk.in_library().empty());
    CHECK(desk.on_phone() == heic_on_phone);
}
