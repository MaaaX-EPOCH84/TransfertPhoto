#include "core/gvfs_devices.hpp"

#include "core/deleter.hpp"
#include "core/inventory.hpp"
#include "core/patient_source.hpp"
#include "fake_deleter.hpp"
#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.
//
// Les montages sont ici des dossiers ordinaires, nommés comme GVFS 1.54 les
// nomme d'après son code ; aucun appareil réel n'a servi à les relever.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::FakeDeleter;
using test_support::TempDir;
using test_support::write_file;

namespace {

const std::string pixel = "mtp:host=Google_Pixel_7_28021FDH2000AB";
const std::string iphone = "afc:host=00008030-001A2B3C4D5E6F70";
const std::string iphone_ptp = "gphoto2:host=Apple_Inc._iPhone_000080300012ABCD";

struct Desk {
    TempDir directory;
    fs::path mounts = directory.path() / "gvfs";
    fs::path usb = directory.path() / "usb";
    GvfsCatalog catalog{mounts, usb};

    Desk() { fs::create_directories(mounts); }

    void plug(const std::string& port, const std::string& vendor, const std::string& product, const std::string& serial)
    {
        write_file(usb / port / "manufacturer", vendor + "\n");
        write_file(usb / port / "product", product + "\n");
        write_file(usb / port / "serial", serial + "\n");
    }
    void mount(const std::string& name) { fs::create_directories(mounts / name); }

    std::vector<std::string> names()
    {
        std::vector<std::string> result;
        for (const auto& device : catalog.connected())
            result.push_back(device.name);
        return result;
    }
};

std::vector<std::string> paths(Source& source, ScanOutcome expected = ScanOutcome::completed)
{
    std::vector<std::string> result;
    const auto scan = source.scan([&](const SourceEntry& entry) { result.push_back(entry.relative_path); }, {});
    CHECK(scan.outcome == expected);
    CHECK(scan.errors.empty());
    std::ranges::sort(result);
    return result;
}

using Strings = std::vector<std::string>;

} // namespace

TEST_CASE("gvfs : les telephones et appareils photo montes, et eux seuls")
{
    Desk desk;
    desk.mount(pixel);
    desk.mount("gphoto2:host=Canon_Inc._Canon_Digital_Camera");
    desk.mount("smb-share:server=nas,share=photos");
    desk.mount("afc:host=00008030-001A2B3C4D5E6F70,port=3");
    desk.mount("mtp:host=");
    desk.plug("1-2", "Google", "Pixel 7", "28021FDH2000AB");

    const auto devices = desk.catalog.connected();
    REQUIRE(devices.size() == 2);
    CHECK(devices[0] == DeviceInfo{"gphoto2:host=Canon_Inc._Canon_Digital_Camera", "Canon Inc. Canon Digital Camera"});
    CHECK(devices[1] == DeviceInfo{pixel, "Google Pixel 7"});
}

TEST_CASE("gvfs : sans dossier de montages, aucun appareil")
{
    TempDir directory;
    GvfsCatalog catalog(directory.path() / "gvfs", directory.path() / "usb");
    CHECK(catalog.connected().empty());
}

TEST_CASE("gvfs : le nom vient de l'USB, sans repeter la marque")
{
    Desk desk;
    desk.mount("mtp:host=SAMSUNG_SAMSUNG_Android_R58M12345");
    desk.mount("gphoto2:host=%5Busb%3A001%2C005%5D");
    desk.plug("1-1", "SAMSUNG", "SAMSUNG_Android", "R58M12345");
    desk.plug("1-3", "Autre", "Souris", "M12345"); // fin du numéro seulement
    desk.plug("1-4", "Autre", "Clavier", "");
    CHECK(desk.names() == Strings{"SAMSUNG Android", "[usb:001,005]"});
}

TEST_CASE("gvfs : un numero de serie est compare comme udev l'ecrit")
{
    Desk desk;
    desk.mount("mtp:host=ACME_Phone_AB_12_3");
    desk.plug("1-1", "ACME", "Phone", " AB  12/3 ");
    CHECK(desk.names() == Strings{"ACME Phone"});
}

TEST_CASE("gvfs : un iPhone monte deux fois n'est montre que par afc")
{
    Desk desk;
    desk.mount("afc:host=00008030-0012ABCD");
    desk.mount(iphone_ptp);
    desk.plug("1-1", "Apple Inc.", "iPhone", "000080300012ABCD");

    auto devices = desk.catalog.connected();
    REQUIRE(devices.size() == 1);
    CHECK(devices[0] == DeviceInfo{"afc:host=00008030-0012ABCD", "Apple iPhone"});

    // Sans afc, il reste l'autre ; un second iPhone ne le masque pas.
    fs::remove_all(desk.mounts / "afc:host=00008030-0012ABCD");
    desk.mount(iphone);
    devices = desk.catalog.connected();
    REQUIRE(devices.size() == 2);
    CHECK(devices[0] == DeviceInfo{iphone_ptp, "Apple iPhone"});
    CHECK(devices[1] == DeviceInfo{iphone, "iPhone ou iPad"});
}

TEST_CASE("gvfs : seul un iPhone lu comme un appareil photo peut convertir ses photos")
{
    Desk desk;
    const auto may_convert = [&](const std::string& id) { return desk.catalog.open({id, "x"})->may_convert_photos(); };
    // Branché ou non : la fenêtre le demande à la source, pas au montage.
    CHECK(may_convert(iphone_ptp));
    CHECK_FALSE(may_convert(iphone));
    CHECK_FALSE(may_convert(pixel));
    CHECK_FALSE(may_convert("gphoto2:host=Canon_Inc._Canon_Digital_Camera"));
    CHECK_FALSE(may_convert("usb:VID_05AC:0000"));
}

TEST_CASE("gvfs : deux appareils du meme modele se distinguent")
{
    Desk desk;
    desk.mount("mtp:host=Google_Pixel_7_AAAA1111");
    desk.mount("mtp:host=Google_Pixel_7_BBBB2222");
    desk.plug("1-1", "Google", "Pixel 7", "AAAA1111");
    desk.plug("1-2", "Google", "Pixel 7", "BBBB2222");
    CHECK(desk.names() == Strings{"Google Pixel 7 (…1111)", "Google Pixel 7 (…2222)"});
}

TEST_CASE("gvfs : seuls les dossiers DCIM de chaque memoire sont parcourus")
{
    Desk desk;
    const auto root = desk.mounts / pixel;
    write_file(root / "Internal storage/DCIM/Camera/a.jpg", "a");
    write_file(root / "Internal storage/Android/media/WhatsApp/b.jpg", "b");
    write_file(root / "SD card/dcim/c.jpg", "c");
    write_file(root / "Clé/Pictures/d.jpg", "d");
    const auto source = desk.catalog.open({pixel, "Pixel"});
    CHECK(paths(*source) == Strings{"Internal storage/DCIM/Camera/a.jpg", "SD card/dcim/c.jpg"});
}

TEST_CASE("gvfs : un DCIM a la racine suffit")
{
    Desk desk;
    const auto root = desk.mounts / iphone;
    write_file(root / "DCIM/100APPLE/IMG_0001.HEIC", "a");
    write_file(root / "PhotoData/DCIM/miniature.jpg", "b");
    const auto source = desk.catalog.open({iphone, "iPhone"});
    CHECK(paths(*source) == Strings{"DCIM/100APPLE/IMG_0001.HEIC"});
}

TEST_CASE("gvfs : sans DCIM, tout l'appareil est parcouru")
{
    Desk desk;
    const auto root = desk.mounts / iphone_ptp;
    write_file(root / "store_00010001/202612__/IMG_0001.HEIC", "a");
    write_file(root / "b.jpg", "b");
    const auto source = desk.catalog.open({iphone_ptp, "iPhone"});
    CHECK(paths(*source) == Strings{"b.jpg", "store_00010001/202612__/IMG_0001.HEIC"});
}

TEST_CASE("gvfs : une memoire illisible est notee, les autres sont lues")
{
    if (::geteuid() == 0)
        SKIP("root lit tout");
    Desk desk;
    const auto root = desk.mounts / pixel;
    write_file(root / "Interne/DCIM/a.jpg", "a");
    fs::create_directories(root / "Carte");
    fs::permissions(root / "Carte", fs::perms::none);
    const auto source = desk.catalog.open({pixel, "Pixel"});
    int count = 0;
    const auto result = source->scan([&](const SourceEntry&) { ++count; }, {});
    fs::permissions(root / "Carte", fs::perms::owner_all);
    CHECK(result.outcome == ScanOutcome::completed);
    CHECK(count == 1);
    REQUIRE(result.errors.size() == 1);
    CHECK(result.errors[0].relative_path == "Carte");
}

TEST_CASE("gvfs : la meme source sert avant, pendant et apres un debranchement")
{
    Desk desk;
    const auto root = desk.mounts / pixel;
    const auto source = desk.catalog.open({pixel, "Pixel de Zoé"});
    REQUIRE(source);
    std::array<std::byte, 8> buffer{};
    std::error_code error;
    CHECK(source->display_name() == "Pixel de Zoé");
    CHECK_FALSE(source->is_available());
    CHECK(paths(*source, ScanOutcome::source_unavailable).empty());
    CHECK(source->read_range("Interne/DCIM/a.jpg", 0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
    CHECK(source->remove_permanently("Interne/DCIM/a.jpg") == std::errc::no_such_device);

    write_file(root / "Interne/DCIM/a.jpg", "abcdef");
    CHECK(source->is_available());
    CHECK(paths(*source).size() == 1);
    CHECK(source->read_range("Interne/DCIM/a.jpg", 2, buffer, error) == 4);
    CHECK_FALSE(error);
    CHECK(buffer[0] == std::byte{'c'});
    CHECK(source->read_range("Interne/DCIM/absent.jpg", 0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_file_or_directory);

    CHECK(source->is_device());
    const auto file = source->open_file("Interne/DCIM/a.jpg");
    CHECK(file->read(4, buffer, error) == 2);

    fs::remove_all(root);
    CHECK_FALSE(source->is_available());
    CHECK(source->read_range("Interne/DCIM/a.jpg", 0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
    // Le fichier resté ouvert ne cache pas le départ de l'appareil.
    CHECK(file->read(0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
}

TEST_CASE("gvfs : debranche pendant le parcours, la perte est dite")
{
    Desk desk;
    const auto root = desk.mounts / pixel;
    write_file(root / "Interne/DCIM/a.jpg", "a");
    const auto source = desk.catalog.open({pixel, "Pixel"});
    const auto result = source->scan([&](const SourceEntry&) { fs::remove_all(root); }, {});
    CHECK(result.outcome == ScanOutcome::source_unavailable);
}

TEST_CASE("gvfs : un montage vide est un telephone verrouille, donc absent, jusqu'a ce qu'il se remplisse")
{
    Desk desk;
    desk.mount(pixel);
    const auto source = desk.catalog.open({pixel, "Pixel"});
    CHECK_FALSE(source->is_available());
    CHECK(paths(*source, ScanOutcome::source_unavailable).empty());
    std::array<std::byte, 8> buffer{};
    std::error_code error;
    CHECK(source->read_range("Interne/DCIM/a.jpg", 0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
    CHECK(source->remove_permanently("Interne/DCIM/a.jpg") == std::errc::no_such_device);

    PatientSource patient(
        *source, {},
        [&](bool waiting) {
            if (waiting)
                write_file(desk.mounts / pixel / "Interne/DCIM/a.jpg", "a");
        },
        {std::chrono::milliseconds(1), std::chrono::milliseconds(5)});
    CHECK(paths(patient) == Strings{"Interne/DCIM/a.jpg"});
}

TEST_CASE("gvfs : un parcours arrete s'arrete")
{
    Desk desk;
    write_file(desk.mounts / pixel / "Interne/DCIM/a.jpg", "a");
    const auto source = desk.catalog.open({pixel, "Pixel"});
    std::stop_source stop;
    stop.request_stop();
    int count = 0;
    CHECK(source->scan([&](const SourceEntry&) { ++count; }, stop.get_token()).outcome == ScanOutcome::interrupted);
    CHECK(count == 0);
}

TEST_CASE("gvfs : ni chemin local ni corbeille, suppression definitive et confirmee")
{
    Desk desk;
    const auto photo = desk.mounts / pixel / "Interne/DCIM/a.jpg";
    write_file(photo, "a");
    const auto source = desk.catalog.open({pixel, "Pixel"});
    CHECK_FALSE(source->local_path("Interne/DCIM/a.jpg"));
    CHECK_FALSE(source->has_trash());

    FakeDeleter deleter;
    std::error_code error;
    CHECK(delete_from_source(deleter, *source, "Interne/DCIM/a.jpg", false, error) == DeletionOutcome::no_trash);
    CHECK(fs::exists(photo));
    CHECK(delete_from_source(deleter, *source, "Interne/DCIM/a.jpg", true, error) == DeletionOutcome::deleted);
    CHECK_FALSE(fs::exists(photo));
}

TEST_CASE("gvfs : une identite etrangere ne mene a aucun dossier")
{
    Desk desk;
    write_file(desk.directory.path() / "ailleurs/DCIM/a.jpg", "a");
    desk.mount("smb-share:server=nas,share=photos");
    for (const std::string id :
         {"", "..", "mtp:host=../../ailleurs", "../ailleurs", "smb-share:server=nas,share=photos"}) {
        INFO(id);
        const auto source = desk.catalog.open({id, "?"});
        CHECK_FALSE(source->is_available());
        // Ce fichier existe : seule l'absence de l'appareil empêche de le lire.
        std::array<std::byte, 1> buffer{};
        std::error_code error;
        CHECK(source->read_range((desk.directory.path() / "ailleurs/DCIM/a.jpg").string(), 0, buffer, error) == 0);
        CHECK(error == std::errc::no_such_device);
    }
}

TEST_CASE("gvfs : l'inventaire d'un telephone garde les accompagnants")
{
    Desk desk;
    const auto camera = desk.mounts / pixel / "Interne/DCIM/Camera";
    write_file(camera / "a.jpg", "\xFF\xD8\xFF\xE0 une photo");
    write_file(camera / "a.xmp", "<x/>");
    write_file(camera / ".trashed-b.jpg", "\xFF\xD8\xFF\xE0 jetee");
    const auto source = desk.catalog.open({pixel, "Pixel"});
    const auto inventory = take_inventory(*source, {});
    REQUIRE(inventory.media.size() == 1);
    CHECK(inventory.media[0].entry.relative_path == "Interne/DCIM/Camera/a.jpg");
    CHECK(inventory.media[0].companions.size() == 1);
}
