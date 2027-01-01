#define INITGUID // voir fake_wpd.hpp
#include "fake_wpd.hpp"

#include "core/wpd_devices.hpp"
#include "core/wpd_session.hpp"

#include "core/inventory.hpp"
#include "core/object_source.hpp"
#include "core/wpd_values.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.
//
// Aucun appareil ici, ni sur les machines de la CI : WPD est simulé par des
// objets COM, sous les vraies collections de valeurs de Windows.

using Microsoft::WRL::ComPtr;
using namespace transfertphoto;
using test_support::FakeWpdDevice;
using test_support::WpdObject;
using test_support::WpdState;

namespace {

const std::string jpeg = "\xFF\xD8\xFF\xE0 une photo";

WpdObject storage(std::wstring id, std::wstring name)
{
    WpdObject object;
    object.id = std::move(id);
    object.parent = WPD_DEVICE_OBJECT_ID;
    object.name = std::move(name);
    object.type = WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT;
    object.category = WPD_FUNCTIONAL_CATEGORY_STORAGE;
    return object;
}

WpdObject folder(std::wstring id, std::wstring parent, std::wstring name)
{
    WpdObject object;
    object.id = std::move(id);
    object.parent = std::move(parent);
    object.file_name = std::move(name);
    object.type = WPD_CONTENT_TYPE_FOLDER;
    return object;
}

WpdObject photo(std::wstring id, std::wstring parent, std::wstring name, std::string content)
{
    WpdObject object;
    object.id = std::move(id);
    object.parent = std::move(parent);
    object.file_name = std::move(name);
    object.content = std::move(content);
    return object;
}

struct Phone {
    ComRuntime com;
    WpdState state;
    std::shared_ptr<DeviceSession> session;

    Phone()
    {
        state.objects = {storage(L"s1", L"Mémoire interne"), folder(L"o1", L"s1", L"DCIM"),
                         photo(L"o2", L"o1", L"IMG_1.JPG", jpeg)};
        auto camera = storage(L"camera", L"Appareil photo");
        camera.category = WPD_FUNCTIONAL_CATEGORY_STILL_IMAGE_CAPTURE;
        state.objects.push_back(camera);
        open();
    }

    void open()
    {
        ComPtr<IPortableDevice> device;
        device.Attach(new FakeWpdDevice(state));
        session = make_wpd_session(*device.Get());
    }

    std::vector<DeviceObject> children(std::string_view id, std::error_code& error)
    {
        std::vector<DeviceObject> found;
        session->children(
            id,
            [&](DeviceObject object) {
                found.push_back(std::move(object));
                return true;
            },
            error);
        return found;
    }

    std::string read(std::uint64_t offset, std::size_t size, std::error_code& error)
    {
        return read(*session->open("o2"), offset, size, error);
    }
    static std::string read(SourceFile& file, std::uint64_t offset, std::size_t size, std::error_code& error)
    {
        std::vector<std::byte> buffer(size);
        const auto count = file.read(offset, buffer, error);
        return {reinterpret_cast<const char*>(buffer.data()), count};
    }
};

// 5000 octets tous différents de leurs voisins.
std::string numbers()
{
    std::string content;
    while (content.size() < 5000)
        content += std::to_string(content.size()) + ',';
    content.resize(5000);
    return content;
}

} // namespace

TEST_CASE("wpd ne montre que les memoires a la racine")
{
    Phone phone;
    REQUIRE(phone.session);
    std::error_code error;
    const auto storages = phone.children("", error);
    CHECK_FALSE(error);
    REQUIRE(storages.size() == 1);
    CHECK(storages[0].id == "s1");
    CHECK(storages[0].name == "Mémoire interne");
    CHECK(storages[0].folder);
}

TEST_CASE("wpd rend les proprietes d'un objet")
{
    Phone phone;
    auto& photo_1 = phone.state.objects[2];
    photo_1.modified = 45'487.0 + 9.5 / 24;
    photo_1.created = 40'000.0;
    photo_1.hidden = true;
    std::error_code error;
    const auto children = phone.children("o1", error);
    REQUIRE(children.size() == 1);
    CHECK(children[0].id == "o2");
    CHECK(children[0].name == "IMG_1.JPG");
    CHECK_FALSE(children[0].folder);
    CHECK(children[0].hidden);
    CHECK(children[0].size == jpeg.size());
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(children[0].modified.time_since_epoch());
    CHECK(local_from_unix_seconds(seconds.count()) == LocalDateTime{2024, 7, 14, 9, 30, 0, 0});

    // Sans date de modification, celle de création ; sans nom de fichier, le
    // nom à montrer ; sans taille, rien.
    photo_1.modified.reset();
    photo_1.file_name.clear();
    photo_1.name = L"Été";
    photo_1.sized = false;
    const auto again = phone.session->describe("o2", error);
    CHECK_FALSE(error);
    REQUIRE(again);
    CHECK(again->name == "Été");
    CHECK_FALSE(again->size);
    CHECK(again->modified < children[0].modified);
    CHECK(again->modified > std::chrono::system_clock::time_point{});

    CHECK_FALSE(phone.session->describe("absent", error));
    CHECK(error == std::errc::no_such_file_or_directory);
}

TEST_CASE("wpd lit les grands dossiers par lots")
{
    Phone phone;
    // Des nombres autour de la taille d'un lot, dont un multiple exact.
    for (const std::size_t count : {0U, 1U, 31U, 32U, 33U, 64U, 100U}) {
        phone.state.objects.resize(2);
        for (std::size_t i = 0; i < count; ++i)
            phone.state.objects.push_back(photo(L"p" + std::to_wstring(i), L"o1", L"P.JPG", jpeg));
        std::error_code error;
        const auto children = phone.children("o1", error);
        CHECK_FALSE(error);
        REQUIRE(children.size() == count);
        if (count > 0)
            CHECK(children.back().id == "p" + std::to_string(count - 1));
    }
}

TEST_CASE("wpd s'arrete de lister a la demande")
{
    Phone phone;
    for (int i = 0; i < 40; ++i)
        phone.state.objects.push_back(photo(L"p" + std::to_wstring(i), L"o1", L"P.JPG", jpeg));
    std::error_code error;
    int seen = 0;
    phone.session->children("o1", [&](const DeviceObject&) { return ++seen < 3; }, error);
    CHECK(seen == 3);
    CHECK_FALSE(error);
}

TEST_CASE("wpd continue apres un objet illisible")
{
    Phone phone;
    phone.state.objects[2].failure = E_FAIL;
    phone.state.objects.push_back(photo(L"o3", L"o1", L"IMG_2.JPG", jpeg));
    std::error_code error;
    const auto children = phone.children("o1", error);
    CHECK(error);
    REQUIRE(children.size() == 1);
    CHECK(children[0].name == "IMG_2.JPG");
}

TEST_CASE("wpd repasse quand l'appareil est occupe")
{
    Phone phone;
    phone.state.busy = 2;
    std::error_code error;
    CHECK(phone.children("o1", error).size() == 1);
    CHECK_FALSE(error);
}

TEST_CASE("wpd lit un fichier n'importe ou")
{
    Phone phone;
    const auto content = numbers();
    phone.state.objects[2].content = content;
    bool seekable = true;
    SECTION("l'appareil sait se deplacer") {}
    SECTION("l'appareil ne lit que d'un bout a l'autre") { seekable = false; }
    phone.state.seekable = seekable;
    for (const DWORD best : {DWORD{0}, DWORD{7}, DWORD{4096}}) {
        for (const ULONG most : {ULONG{5}, ULONG{1'000'000}}) {
            phone.state.best_size = best;
            phone.state.most_per_read = most;
            const auto file = phone.session->open("o2");
            std::error_code error;
            for (const std::size_t offset : {0U, 100U, 200U, 4990U, 50U, 5000U, 4999U, 9000U, 1U}) {
                const auto expected = offset < content.size() ? content.substr(offset, 100) : std::string();
                CHECK(Phone::read(*file, offset, 100, error) == expected);
                CHECK_FALSE(error);
            }
            CHECK(Phone::read(*file, 0, 6000, error) == content);
        }
    }
    CHECK_FALSE(phone.state.overlapped);
}

TEST_CASE("wpd n'ouvre un fichier qu'une fois pour le lire en entier")
{
    Phone phone;
    const auto content = numbers();
    phone.state.objects[2].content = content;
    const auto file = phone.session->open("o2");
    CHECK(phone.state.streams == 0);
    std::string all;
    std::error_code error;
    for (std::size_t offset = 0; offset < content.size(); offset += 1000)
        all += Phone::read(*file, offset, 1000, error);
    CHECK(all == content);
    CHECK(Phone::read(*file, 5000, 1, error).empty());
    CHECK_FALSE(error);
    CHECK(phone.state.streams == 1);
}

TEST_CASE("wpd supprime un fichier")
{
    Phone phone;
    CHECK_FALSE(phone.session->remove("o2"));
    CHECK(phone.state.find(L"o2") == nullptr);
    CHECK(phone.session->remove("o2") == std::errc::no_such_file_or_directory);
}

TEST_CASE("wpd rapporte une suppression refusee")
{
    Phone phone;
    SECTION("par l'appel")
    {
        phone.state.deletion = E_ACCESSDENIED;
        CHECK(phone.session->remove("o2") == std::errc::operation_not_supported);
    }
    SECTION("dans le detail")
    {
        phone.state.deletion_detail = HRESULT_FROM_WIN32(ERROR_WRITE_PROTECT);
        CHECK(phone.session->remove("o2") == std::errc::operation_not_supported);
    }
    SECTION("par MTP")
    {
        phone.state.deletion_detail = static_cast<HRESULT>(0x8004200DU);
        CHECK(phone.session->remove("o2") == std::errc::operation_not_supported);
    }
    SECTION("par une panne")
    {
        phone.state.deletion_detail = HRESULT_FROM_WIN32(ERROR_GEN_FAILURE);
        const auto error = phone.session->remove("o2");
        CHECK(error);
        CHECK(error != std::errc::operation_not_supported);
    }
    SECTION("sans dire pourquoi")
    {
        phone.state.deletion = S_FALSE;
        CHECK(phone.session->remove("o2"));
    }
    CHECK(phone.state.find(L"o2") != nullptr);
}

TEST_CASE("wpd rouvre un fichier apres une panne")
{
    Phone phone;
    const auto file = phone.session->open("o2");
    std::error_code error;
    CHECK(Phone::read(*file, 0, 4, error) == jpeg.substr(0, 4));
    phone.state.down = E_FAIL;
    CHECK(Phone::read(*file, 4, 4, error).empty());
    CHECK(error);
    phone.state.down = S_OK;
    CHECK(Phone::read(*file, 4, 4, error) == jpeg.substr(4, 4));
    CHECK_FALSE(error);
    CHECK(phone.state.streams == 2);
}

TEST_CASE("wpd rapporte un appareil debranche")
{
    Phone phone;
    const auto file = phone.session->open("o2");
    std::error_code error;
    CHECK(Phone::read(*file, 0, 4, error).size() == 4);
    phone.state.down = HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
    CHECK(Phone::read(*file, 4, 4, error).empty());
    CHECK(error == std::errc::no_such_device);
    CHECK(phone.children("o1", error).empty());
    CHECK(error == std::errc::no_such_device);
    CHECK(phone.session->remove("o2") == std::errc::no_such_device);
    phone.session.reset();
    phone.open();
    CHECK_FALSE(phone.session);
}

TEST_CASE("wpd libere tout, et un fichier survit a sa connexion")
{
    Phone phone;
    {
        const auto file = phone.session->open("o2");
        std::error_code error;
        (void)phone.children("o1", error);
        CHECK(Phone::read(*file, 0, 4, error).size() == 4);
        phone.session.reset();
        CHECK(phone.state.alive > 0);
        CHECK(Phone::read(*file, 4, 4, error).size() == 4);
        CHECK_FALSE(error);
    }
    CHECK(phone.state.alive == 0);
}

TEST_CASE("wpd sert a plusieurs fils une question a la fois")
{
    Phone phone;
    const auto content = numbers();
    phone.state.objects[2].content = content;
    phone.state.best_size = 16;
    std::vector<std::string> read(4);
    {
        std::vector<std::jthread> threads;
        for (auto& result : read)
            threads.emplace_back([&] {
                const auto file = phone.session->open("o2");
                std::error_code error;
                result = Phone::read(*file, 0, 5000, error);
                for (int i = 0; i < 20; ++i)
                    (void)phone.children("o1", error);
            });
    }
    for (const auto& result : read)
        CHECK(result == content);
    CHECK_FALSE(phone.state.overlapped);
}

TEST_CASE("COM tenu pret laisse la corbeille choisir son modele")
{
    HRESULT without = E_FAIL;
    HRESULT apartment = E_FAIL;
    std::thread([&] {
        // Dans le fil même du transfert, qui passera ensuite par la corbeille.
        const ComRuntime com;
        // Sans rien initialiser, un fil peut créer un objet.
        ComPtr<IUnknown> object;
        without = ::CoCreateInstance(__uuidof(PortableDeviceValues), nullptr, CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(object.GetAddressOf()));
        object.Reset();
        apartment = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(apartment))
            ::CoUninitialize();
    }).join();
    CHECK(SUCCEEDED(without));
    CHECK(apartment == S_OK);
}

TEST_CASE("la source d'un appareil wpd s'inventorie")
{
    class Connector final : public DeviceConnector {
    public:
        explicit Connector(std::shared_ptr<DeviceSession> session) : session_(std::move(session)) {}
        bool is_present() const override { return true; }
        std::shared_ptr<DeviceSession> connect() override { return session_; }

    private:
        std::shared_ptr<DeviceSession> session_;
    };
    Phone phone;
    phone.state.objects.push_back(photo(L"o3", L"o1", L"IMG_1.xmp", "<x/>"));
    ObjectSource source(std::make_unique<Connector>(phone.session), "Pixel de Zoé");
    const auto inventory = take_inventory(source, {});
    REQUIRE(inventory.media.size() == 1);
    CHECK(inventory.media[0].entry.relative_path == "Mémoire interne/DCIM/IMG_1.JPG");
    CHECK(inventory.media[0].companions.size() == 1);
    CHECK(inventory.anomaly_count() == 0);
    CHECK_FALSE(source.remove_permanently("Mémoire interne/DCIM/IMG_1.JPG"));
    CHECK(phone.state.find(L"o2") == nullptr);
}

TEST_CASE("les appareils de Windows se listent")
{
    WpdCatalog catalog;
    for (const auto& device : catalog.connected()) {
        CHECK_FALSE(device.id.empty());
        CHECK_FALSE(device.name.empty());
    }
    const auto source = catalog.open({"usb:VID_0000:ABSENT", "Un appareil absent"});
    REQUIRE(source);
    CHECK(source->display_name() == "Un appareil absent");
    CHECK_FALSE(source->is_available());
    std::error_code error;
    std::byte buffer[4]{};
    CHECK(source->read_range("DCIM/a.jpg", 0, buffer, error) == 0);
    CHECK(error == std::errc::no_such_device);
    // Branché ou non, seul un iPhone peut convertir ses photos.
    CHECK_FALSE(source->may_convert_photos());
    CHECK(catalog.open({"usb:VID_05AC:ABSENT", "Un iPhone absent"})->may_convert_photos());
}

TEST_CASE("le Plug and Play donne un appareil et son parent")
{
    // Aucun téléphone ici, mais toute machine a un disque.
    const GUID disks{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
    const auto devices = present_devices(disks);
    CHECK_FALSE(devices.empty());
    for (const auto& device : devices) {
        CHECK_FALSE(device.interface_name.empty());
        REQUIRE(device.instances.size() == 2);
        CHECK(device.instances[0].find('\\') != std::string::npos);
        CHECK(device.instances[1].find('\\') != std::string::npos);
        CHECK(wpd_identity(device.instances));
    }
}
