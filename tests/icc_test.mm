#include "core/icc_devices.hpp"
#include "core/icc_hub.hpp"

#include "core/inventory.hpp"
#include "core/object_source.hpp"
#include "core/patient_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.
//
// Aucun appareil ici, ni sur les machines de la CI. Les appareils sont de
// simples objets qui répondent aux mêmes messages que ceux d'ImageCaptureCore,
// d'après la documentation d'Apple, et font leurs annonces dans le fil
// principal ; leurs lectures répondent dans un autre.

using namespace std::chrono_literals;
using namespace transfertphoto;

namespace {
std::atomic<int> alive{0}; // objets simulés pas encore libérés
}

@interface FakeItem : NSObject {
@public
    NSString* _name;
    NSDate* _modificationDate;
    NSDate* _creationDate;
}
- (instancetype)initWithName:(NSString*)name;
- (NSString*)name;
- (NSDate*)modificationDate;
- (NSDate*)creationDate;
@end

@implementation FakeItem
- (instancetype)initWithName:(NSString*)name
{
    self = [super init];
    _name = [name copy];
    ++alive;
    return self;
}
- (void)dealloc
{
    [_name release];
    [_modificationDate release];
    [_creationDate release];
    --alive;
    [super dealloc];
}
- (NSString*)name
{
    return _name;
}
- (NSDate*)modificationDate
{
    return _modificationDate;
}
- (NSDate*)creationDate
{
    return _creationDate;
}
@end

@interface FakeFolder : FakeItem {
@public
    NSMutableArray* _contents;
}
- (NSArray*)contents;
@end

@implementation FakeFolder
- (instancetype)initWithName:(NSString*)name
{
    self = [super initWithName:name];
    _contents = [[NSMutableArray alloc] init];
    return self;
}
- (void)dealloc
{
    [_contents release];
    [super dealloc];
}
- (BOOL)isKindOfClass:(Class)wanted
{
    return wanted == [ICCameraFolder class] || [super isKindOfClass:wanted];
}
- (NSArray*)contents
{
    return _contents;
}
@end

@interface FakeFile : FakeItem {
@public
    NSData* _bytes;
    off_t _announced; // la taille annoncée, qui peut être fausse
    NSArray* _sidecars;
    BOOL _fails;
    BOOL _empty; // rend zéro octet, sans erreur
    BOOL _silent;
    BOOL _failsAtEnd;
    NSDate* _fileDate;
    std::atomic<int> _questions;
}
- (off_t)fileSize;
- (NSString*)originalFilename;
- (NSDate*)fileModificationDate;
- (NSArray*)sidecarFiles;
- (void)requestReadDataAtOffset:(off_t)offset
                         length:(off_t)length
                     completion:(void (^)(NSData*, NSError*))completion;
@end

@implementation FakeFile
- (void)dealloc
{
    [_bytes release];
    [_sidecars release];
    [_fileDate release];
    [super dealloc];
}
- (off_t)fileSize
{
    return _announced;
}
- (NSString*)originalFilename
{
    return _name;
}
- (NSDate*)fileModificationDate
{
    return _fileDate;
}
- (NSArray*)sidecarFiles
{
    return _sidecars;
}
- (void)requestReadDataAtOffset:(off_t)offset
                         length:(off_t)length
                     completion:(void (^)(NSData*, NSError*))completion
{
    ++_questions;
    if (_silent)
        return;
    const auto size = static_cast<off_t>([_bytes length]);
    const bool past = offset >= size;
    NSData* data = nil;
    NSError* error = nil;
    if (_fails || (past && _failsAtEnd))
        error = [NSError errorWithDomain:@"essai" code:-1 userInfo:nil];
    else if (_empty || past)
        data = [NSData data];
    else
        data = [_bytes subdataWithRange:NSMakeRange(static_cast<NSUInteger>(offset),
                                                    static_cast<NSUInteger>(std::min(length, size - offset)))];
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
      completion(data, error);
    });
}
@end

@interface FakeCamera : NSObject {
@public
    id _delegate;
    NSString* _name;
    NSString* _serial;
    NSString* _persistent;
    NSString* _transport;
    ICDeviceType _type;
    NSMutableArray* _contents;
    NSMutableArray* _capabilities;
    NSUInteger _percent;
    ICMediaPresentation _presentation;
    BOOL _restricted;
    BOOL _locked;
    BOOL _refusesSession;
    BOOL _announcesCatalogue;
    int _opens;
    int _closes;
    int _deletionThreads; // suppressions demandées
    NSString* _deletionError;
    BOOL _deletionFails;
}
@end

@implementation FakeCamera
- (instancetype)init
{
    self = [super init];
    _name = @"iPhone de Zoé";
    _serial = @"000080300012ABCD";
    _persistent = @"";
    _transport = @"ICTransportTypeUSB";
    _type = ICDeviceTypeCamera;
    _contents = [[NSMutableArray alloc] init];
    _capabilities = [[NSMutableArray alloc] initWithObjects:ICCameraDeviceCanDeleteOneFile, nil];
    _percent = 100;
    _announcesCatalogue = YES;
    ++alive;
    return self;
}
- (void)dealloc
{
    [_contents release];
    [_capabilities release];
    --alive;
    [super dealloc];
}
- (void)setDelegate:(id)delegate
{
    _delegate = delegate;
}
- (ICDeviceType)type
{
    return _type;
}
- (NSString*)name
{
    return _name;
}
- (NSString*)serialNumberString
{
    return _serial;
}
- (NSString*)persistentIDString
{
    return _persistent;
}
- (NSString*)UUIDString
{
    return @"uuid";
}
- (int)usbVendorID
{
    return 0x05AC;
}
- (NSString*)transportType
{
    return _transport;
}
- (NSArray*)capabilities
{
    return _capabilities;
}
- (NSArray*)contents
{
    return _contents;
}
- (NSUInteger)contentCatalogPercentCompleted
{
    return _percent;
}
- (BOOL)isLocked
{
    return _locked;
}
- (BOOL)isAccessRestrictedAppleDevice
{
    return _restricted;
}
- (void)setMediaPresentation:(ICMediaPresentation)presentation
{
    _presentation = presentation;
}
- (void)requestOpenSession
{
    ++_opens;
    dispatch_async(dispatch_get_main_queue(), ^{
      NSError* error = _refusesSession ? [NSError errorWithDomain:@"essai" code:-9943 userInfo:nil] : nil;
      [_delegate device:(ICDevice*)self didOpenSessionWithError:error];
      if (error == nil && _announcesCatalogue)
          [_delegate deviceDidBecomeReadyWithCompleteContentCatalog:(ICCameraDevice*)self];
    });
}
- (void)requestCloseSession
{
    ++_closes;
}
- (void)addItem:(FakeItem*)item to:(FakeFolder*)folder
{
    [(folder != nil ? folder->_contents : _contents) addObject:item];
    [_delegate cameraDevice:(ICCameraDevice*)self didAddItems:[NSArray arrayWithObject:(ICCameraItem*)item]];
}
- (NSProgress*)requestDeleteFiles:(NSArray*)files
                     deleteFailed:(void (^)(NSDictionary*))deleteFailed
                       completion:(void (^)(NSDictionary*, NSError*))completion
{
    ++_deletionThreads;
    NSString* reason = _deletionError;
    const BOOL fails = _deletionFails;
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
      if (reason != nil)
          deleteFailed([NSDictionary dictionaryWithObject:[files objectAtIndex:0] forKey:reason]);
      NSString* outcome = fails || reason != nil ? ICDeleteFailed : ICDeleteSuccessful;
      completion([NSDictionary dictionaryWithObject:files forKey:outcome], nil);
    });
    return nil;
}
@end

namespace {

// Assez larges pour une machine de CI chargée.
constexpr IccTiming quick{250ms, 700ms, 2000ms, 20ms, 400ms};

void pump(std::chrono::milliseconds duration)
{
    const auto end = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < end)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, false);
}

// Le travail dans un autre fil, comme dans l'application, pendant que le fil
// principal reçoit les annonces.
void beside(const std::function<void()>& work)
{
    std::atomic<bool> done{false};
    std::thread thread([&] {
        work();
        done = true;
    });
    while (!done)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, false);
    thread.join();
}

NSString* ns(const std::string& text)
{
    return [NSString stringWithUTF8String:text.c_str()];
}

const std::string jpeg = "\xFF\xD8\xFF\xE0 une photo";
const std::string iphone = "usb:05AC:000080300012ABCD";
const std::string path = "Mémoire/DCIM/100APPLE/IMG_0001.JPG";

// Un iPhone ordinaire, branché.
struct Phone {
    std::shared_ptr<IccHub> hub = std::make_shared<IccHub>(quick);
    FakeCamera* camera = [[FakeCamera alloc] init];
    FakeFolder* dcim = nil;
    FakeFolder* apple = nil;
    FakeFile* photo = nil;
    std::unique_ptr<Source> source;

    Phone()
    {
        dcim = folder(nil, "DCIM");
        apple = folder(dcim, "100APPLE");
        photo = file(apple, "IMG_0001.JPG", jpeg);
        plug();
        open();
    }
    ~Phone()
    {
        source.reset();
        [camera release];
        hub.reset();
        pump(30ms);
    }
    Phone(const Phone&) = delete;
    Phone& operator=(const Phone&) = delete;

    void plug() const { hub->device_added((ICDevice*)camera); }
    void unplug() const { hub->device_removed((ICDevice*)camera); }

    void open()
    {
        class Connector final : public DeviceConnector {
        public:
            explicit Connector(std::shared_ptr<IccHub> hub) : hub_(std::move(hub)) {}
            bool is_present() const override { return hub_->is_present(iphone); }
            bool is_preparing() const override { return hub_->is_preparing(iphone); }
            std::shared_ptr<DeviceSession> connect() override { return hub_->connect(iphone); }

        private:
            std::shared_ptr<IccHub> hub_;
        };
        source = std::make_unique<ObjectSource>(std::make_unique<Connector>(hub), "iPhone de Zoé");
    }

    FakeFolder* folder(FakeFolder* parent, const std::string& name) const
    {
        FakeFolder* made = [[[FakeFolder alloc] initWithName:ns(name)] autorelease];
        [camera addItem:made to:parent];
        return made;
    }
    FakeFile* file(FakeFolder* parent, const std::string& name, const std::string& content) const
    {
        FakeFile* made = [[[FakeFile alloc] initWithName:ns(name)] autorelease];
        made->_bytes = [[NSData alloc] initWithBytes:content.data() length:content.size()];
        made->_announced = static_cast<off_t>(content.size());
        [camera addItem:made to:parent];
        return made;
    }

    // Regarde toutes les 10 ms, comme PatientSource.
    bool becomes_available(std::chrono::milliseconds limit = 3s) const
    {
        bool available = false;
        beside([&] {
            const auto end = std::chrono::steady_clock::now() + limit;
            while (!available && std::chrono::steady_clock::now() < end) {
                available = source->is_available();
                std::this_thread::sleep_for(10ms);
            }
        });
        return available;
    }

    std::vector<std::string> paths(ScanOutcome expected = ScanOutcome::completed) const
    {
        std::vector<std::string> found;
        ScanResult result;
        beside([&] {
            result = source->scan([&](const SourceEntry& entry) { found.push_back(entry.relative_path); }, {});
        });
        CHECK(result.outcome == expected);
        CHECK(result.errors.empty());
        std::ranges::sort(found);
        return found;
    }

    std::string read(SourceFile& from, std::uint64_t offset, std::size_t size, std::error_code& error) const
    {
        std::vector<std::byte> buffer(size);
        std::size_t count = 0;
        beside([&] { count = from.read(offset, buffer, error); });
        return {reinterpret_cast<const char*>(buffer.data()), count};
    }
    std::string read(std::uint64_t offset, std::size_t size, std::error_code& error) const
    {
        return read(*source->open_file(path), offset, size, error);
    }
    std::error_code remove(const std::string& which) const
    {
        std::error_code error;
        beside([&] { error = source->remove_permanently(which); });
        return error;
    }
};

} // namespace

TEST_CASE("macOS annonce les appareils, sans les cles ni les cartes")
{
    @autoreleasepool {
        auto hub = std::make_shared<IccHub>(quick);
        FakeCamera* phone = [[[FakeCamera alloc] init] autorelease];
        FakeCamera* card = [[[FakeCamera alloc] init] autorelease];
        card->_serial = @"CARTE";
        card->_transport = ICTransportTypeMassStorage;
        FakeCamera* scanner = [[[FakeCamera alloc] init] autorelease];
        scanner->_serial = @"SCANNER";
        scanner->_type = ICDeviceTypeScanner;
        for (FakeCamera* one : {phone, card, scanner, phone})
            hub->device_added((ICDevice*)one);
        CHECK(hub->connected() == std::vector<DeviceInfo>{{iphone, "iPhone de Zoé"}});
        CHECK(hub->is_present(iphone));
        // Rien n'est demandé à un appareil qu'on n'a pas choisi.
        pump(50ms);
        CHECK(phone->_opens == 0);

        FakeCamera* camera = [[[FakeCamera alloc] init] autorelease];
        camera->_serial = nil;
        camera->_persistent = @"PERSISTANT";
        hub->device_added((ICDevice*)camera);
        const auto both = hub->connected();
        REQUIRE(both.size() == 2);
        CHECK(both[0].name != both[1].name);
        CHECK(std::ranges::count(both, std::string("icc:PERSISTANT"), &DeviceInfo::id) == 1);

        hub->device_removed((ICDevice*)phone);
        CHECK_FALSE(hub->is_present(iphone));
        hub->device_removed((ICDevice*)phone);
        CHECK(hub->connected().size() == 1);
        hub.reset();
    }
}

TEST_CASE("un iPhone se dit absent le temps de lire sa liste, puis se lit")
{
    @autoreleasepool {
        Phone phone;
        beside([&] { CHECK_FALSE(phone.source->is_available()); });
        pump(20ms);
        CHECK(phone.source->is_preparing());
        CHECK(phone.becomes_available());
        CHECK_FALSE(phone.source->is_preparing());
        CHECK(phone.camera->_opens == 1);
        CHECK(phone.camera->_presentation == ICMediaPresentationOriginalAssets);
        CHECK(phone.paths() == std::vector{path});

        std::vector<SourceEntry> entries;
        beside([&] { (void)phone.source->scan([&](const SourceEntry& entry) { entries.push_back(entry); }, {}); });
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].size == jpeg.size());

        Inventory inventory;
        beside([&] { inventory = take_inventory(*phone.source, {}); });
        CHECK(inventory.media.size() == 1);
        CHECK(inventory.anomaly_count() == 0);
        CHECK(phone.source->return_count() == 0);
    }
}

TEST_CASE("la date d'une photo d'iPhone est celle du fichier, a defaut une autre")
{
    @autoreleasepool {
        Phone phone;
        std::int64_t expected = 0;
        SECTION("aucune") {}
        SECTION("creation")
        {
            expected = 1'500'000'000;
            phone.photo->_creationDate = [[NSDate alloc] initWithTimeIntervalSince1970:1'500'000'000];
        }
        SECTION("modification")
        {
            expected = 1'600'000'000;
            phone.photo->_creationDate = [[NSDate alloc] initWithTimeIntervalSince1970:1'500'000'000];
            phone.photo->_modificationDate = [[NSDate alloc] initWithTimeIntervalSince1970:1'600'000'000];
        }
        SECTION("fichier")
        {
            expected = 1'700'000'000;
            phone.photo->_modificationDate = [[NSDate alloc] initWithTimeIntervalSince1970:1'600'000'000];
            phone.photo->_fileDate = [[NSDate alloc] initWithTimeIntervalSince1970:1'700'000'000];
        }
        REQUIRE(phone.becomes_available());
        std::vector<SourceEntry> entries;
        beside([&] { (void)phone.source->scan([&](const SourceEntry& entry) { entries.push_back(entry); }, {}); });
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].modified == std::chrono::system_clock::time_point(std::chrono::seconds(expected)));
    }
}

TEST_CASE("une liste qui se remplit encore n'est pas prete")
{
    @autoreleasepool {
        Phone phone;
        // Annoncée complète, puis suivie d'autres photos : un iPhone
        // déverrouillé après coup.
        beside([&] { CHECK_FALSE(phone.source->is_available()); });
        for (int i = 2; i < 12; ++i) {
            pump(20ms);
            (void)phone.file(phone.apple, "IMG_00" + std::to_string(i) + ".JPG", jpeg);
            bool available = true;
            beside([&] { available = phone.source->is_available(); });
            CHECK_FALSE(available);
        }
        CHECK(phone.becomes_available());
        CHECK(phone.paths().size() == 11);
    }
}

TEST_CASE("une liste jamais annoncee, ou jamais a 100 %, finit par servir")
{
    @autoreleasepool {
        Phone phone;
        SECTION("jamais annoncee") { phone.camera->_announcesCatalogue = NO; }
        SECTION("jamais a 100 %") { phone.camera->_percent = 0; }
        CHECK_FALSE(phone.becomes_available(500ms));
        CHECK(phone.source->is_preparing());
        CHECK(phone.becomes_available());
        CHECK(phone.paths() == std::vector{path});
    }
}

TEST_CASE("un iPhone verrouille est absent jusqu'a ce qu'on le deverrouille")
{
    @autoreleasepool {
        Phone phone;
        phone.camera->_restricted = YES;
        [phone.camera->_contents removeAllObjects];
        CHECK_FALSE(phone.becomes_available(500ms));
        CHECK_FALSE(phone.source->is_preparing());
        CHECK(phone.hub->is_present(iphone));

        phone.camera->_restricted = NO;
        [phone.camera->_delegate cameraDeviceDidRemoveAccessRestriction:(ICDevice*)phone.camera];
        [phone.camera addItem:phone.dcim to:nil];
        CHECK(phone.becomes_available());
        CHECK(phone.paths() == std::vector{path});

        // Verrouillé pendant qu'on s'en sert : la connexion ne vaut plus.
        const auto file = phone.source->open_file(path);
        std::error_code error;
        CHECK(phone.read(*file, 0, 4, error).size() == 4);
        [phone.camera->_delegate cameraDeviceDidEnableAccessRestriction:(ICDevice*)phone.camera];
        CHECK(phone.read(*file, 4, 4, error).empty());
        CHECK(error == std::errc::no_such_device);
    }
}

TEST_CASE("un iPhone verrouille est absent meme s'il montre des photos")
{
    @autoreleasepool {
        Phone phone;
        phone.camera->_restricted = YES;
        CHECK_FALSE(phone.becomes_available(100ms));
        CHECK_FALSE(phone.source->is_preparing());
        CHECK_FALSE(phone.becomes_available(400ms));
    }
}

TEST_CASE("une connexion ne survit ni au verrouillage ni a la fermeture")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        const auto session = phone.hub->connect(iphone);
        REQUIRE(session);
        std::error_code error;
        const auto shown = [&] {
            std::size_t count = 0;
            session->children(
                {},
                [&](const DeviceObject&) {
                    ++count;
                    return true;
                },
                error);
            return count;
        };
        CHECK(shown() == 1);
        std::vector<std::string> left{path};
        SECTION("verrouille puis deverrouille")
        {
            [phone.camera->_delegate cameraDeviceDidEnableAccessRestriction:(ICDevice*)phone.camera];
            [phone.camera->_delegate cameraDeviceDidRemoveAccessRestriction:(ICDevice*)phone.camera];
        }
        SECTION("ferme puis rouvert, avec d'autres photos")
        {
            [phone.camera->_delegate device:(ICDevice*)phone.camera didCloseSessionWithError:nil];
            [phone.apple->_contents removeObject:phone.photo];
            (void)phone.file(phone.apple, "IMG_0009.JPG", jpeg);
            left = {"Mémoire/DCIM/100APPLE/IMG_0009.JPG"};
        }
        // La liste a pu changer : il faut de nouveau attendre qu'elle se pose.
        CHECK_FALSE(phone.hub->connect(iphone));
        CHECK(phone.becomes_available());
        CHECK(shown() == 0);
        CHECK(error == std::errc::no_such_device);
        CHECK(phone.paths() == left);
    }
}

TEST_CASE("une session refusee se redemande")
{
    @autoreleasepool {
        Phone phone;
        phone.camera->_refusesSession = YES;
        CHECK_FALSE(phone.becomes_available(200ms));
        CHECK(phone.camera->_opens > 1);
        CHECK_FALSE(phone.source->is_preparing());
        phone.camera->_refusesSession = NO;
        CHECK(phone.becomes_available());
    }
}

TEST_CASE("un fichier d'iPhone se lit par morceaux")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        std::error_code error;
        CHECK(phone.read(0, 100, error) == jpeg);
        // Une seule question pour un fichier lu d'un coup.
        CHECK(phone.photo->_questions == 1);
        CHECK(phone.read(5, 3, error) == jpeg.substr(5, 3));
        CHECK(phone.read(jpeg.size(), 10, error).empty());
        CHECK_FALSE(error);
        CHECK(phone.read(jpeg.size() + 5, 10, error).empty());
        CHECK_FALSE(error);
        phone.photo->_failsAtEnd = YES;
        CHECK(phone.read(jpeg.size(), 10, error).empty());
        CHECK_FALSE(error);
    }
}

TEST_CASE("une photo plus longue ou plus courte qu'annonce se voit")
{
    @autoreleasepool {
        Phone phone;
        std::error_code error;
        SECTION("plus longue")
        {
            phone.photo->_announced = 5;
            REQUIRE(phone.becomes_available());
            CHECK(phone.read(0, 100, error) == jpeg.substr(0, 5));
            CHECK(phone.read(5, 1, error) == jpeg.substr(5, 1));
            CHECK_FALSE(error);
        }
        SECTION("plus courte")
        {
            phone.photo->_announced = 100;
            REQUIRE(phone.becomes_available());
            CHECK(phone.read(0, 100, error).empty());
            CHECK(error == std::errc::io_error);
        }
        SECTION("rendue vide sans erreur")
        {
            phone.photo->_empty = YES;
            REQUIRE(phone.becomes_available());
            CHECK(phone.read(0, 100, error).empty());
            CHECK(error == std::errc::io_error);
        }
    }
}

TEST_CASE("une lecture en panne ou sans reponse rend une erreur")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        std::error_code error;
        SECTION("en panne")
        {
            phone.photo->_fails = YES;
            (void)phone.read(0, 4, error);
            CHECK(error == std::errc::io_error);
        }
        SECTION("sans reponse")
        {
            phone.photo->_silent = YES;
            (void)phone.read(0, 4, error);
            CHECK(error == std::errc::timed_out);
        }
        CHECK(phone.source->return_count() == 0);
    }
}

TEST_CASE("un debranchement met fin a une lecture sans reponse")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        phone.photo->_silent = YES;
        // Débranché une fois la question posée. Un bloc copierait phone : il
        // n'en prend que l'adresse.
        const Phone* plugged = &phone;
        std::jthread hand([plugged] {
            while (plugged->photo->_questions == 0)
                std::this_thread::sleep_for(1ms);
            dispatch_async(dispatch_get_main_queue(), ^{
              plugged->unplug();
            });
        });
        std::error_code error;
        const auto start = std::chrono::steady_clock::now();
        (void)phone.read(0, 4, error);
        CHECK(error == std::errc::no_such_device);
        CHECK(std::chrono::steady_clock::now() - start < 1500ms);
    }
}

TEST_CASE("un iPhone rebranche est un autre objet, mais le meme appareil")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        const auto file = phone.source->open_file(path);
        std::error_code error;
        CHECK(phone.read(*file, 0, 4, error).size() == 4);

        phone.unplug();
        CHECK_FALSE(phone.source->is_available());
        FakeCamera* again = [[FakeCamera alloc] init];
        [again addItem:phone.dcim to:nil];
        [phone.camera release];
        phone.camera = again;
        phone.plug();
        CHECK(phone.becomes_available());
        CHECK(phone.source->return_count() == 1);
        CHECK(phone.read(*file, 4, 4, error).empty());
        CHECK(error == std::errc::no_such_device);
        CHECK(phone.read(0, 100, error) == jpeg);
    }
}

TEST_CASE("un iPhone supprime une photo, ou dit pourquoi pas")
{
    @autoreleasepool {
        Phone phone;
        std::error_code expected;
        SECTION("supprimee") {}
        SECTION("en lecture seule")
        {
            phone.camera->_deletionError = ICDeleteErrorReadOnly;
            expected = std::make_error_code(std::errc::operation_not_supported);
        }
        SECTION("en panne")
        {
            phone.camera->_deletionFails = YES;
            expected = std::make_error_code(std::errc::io_error);
        }
        SECTION("photos iCloud : suppression impossible")
        {
            [phone.camera->_capabilities removeAllObjects];
            expected = std::make_error_code(std::errc::operation_not_supported);
        }
        SECTION("verrou")
        {
            phone.camera->_locked = YES;
            expected = std::make_error_code(std::errc::operation_not_supported);
        }
        (void)phone.file(phone.apple, "IMG_0002.JPG", jpeg);
        REQUIRE(phone.becomes_available());
        CHECK(phone.remove(path) == expected);
        CHECK(phone.paths().size() == (expected ? 2 : 1));
        if (!expected)
            CHECK(phone.remove(path) == std::errc::no_such_file_or_directory);
        CHECK(phone.source->return_count() == 0);
    }
}

TEST_CASE("les photos ajoutees, renommees ou otees suivent sans rouvrir")
{
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        // La relecture se fait dans le fil principal, à son tour suivant.
        FakeFile* second = phone.file(phone.apple, "IMG_0002.JPG", jpeg);
        CHECK(phone.becomes_available(20ms));
        pump(20ms);
        CHECK(phone.paths().size() == 2);

        [second->_name release];
        second->_name = [@"IMG_0003.JPG" copy];
        [phone.camera->_delegate cameraDevice:(ICCameraDevice*)phone.camera
                               didRenameItems:[NSArray arrayWithObject:(ICCameraItem*)second]];
        pump(20ms);
        CHECK(phone.paths() == std::vector<std::string>{path, "Mémoire/DCIM/100APPLE/IMG_0003.JPG"});

        [phone.dcim->_contents removeObject:phone.apple];
        [phone.camera->_delegate cameraDevice:(ICCameraDevice*)phone.camera
                               didRemoveItems:[NSArray arrayWithObject:(ICCameraItem*)phone.apple]];
        CHECK(phone.paths().empty());
        // Le dossier revenu, son contenu aussi.
        [phone.camera addItem:phone.apple to:phone.dcim];
        pump(20ms);
        CHECK(phone.paths().size() == 2);
        CHECK(phone.source->return_count() == 0);
        CHECK(phone.camera->_opens == 1);
    }
}

TEST_CASE("les accompagnants d'une photo d'iPhone sont dans son dossier")
{
    @autoreleasepool {
        Phone phone;
        FakeFile* aside = [[[FakeFile alloc] initWithName:@"IMG_0001.AAE"] autorelease];
        aside->_bytes = [[NSData alloc] initWithBytes:"<x/>" length:4];
        aside->_announced = 4;
        phone.photo->_sidecars = [[NSArray alloc] initWithObjects:aside, nil];
        SECTION("rattache a la photo seulement") {}
        SECTION("montre aussi dans le dossier") { [phone.camera addItem:aside to:phone.apple]; }
        SECTION("montre dans le dossier par un autre objet") { (void)phone.file(phone.apple, "IMG_0001.AAE", "<x/>"); }
        REQUIRE(phone.becomes_available());
        CHECK(phone.paths() == std::vector<std::string>{"Mémoire/DCIM/100APPLE/IMG_0001.AAE", path});
    }
}

TEST_CASE("un appareil photo a deux cartes montre ses memoires")
{
    @autoreleasepool {
        Phone phone;
        [phone.camera->_contents removeAllObjects];
        for (const char* name : {"Carte 1", "Carte 2"}) {
            FakeFolder* card = phone.folder(nil, name);
            (void)phone.file(card, "hors.jpg", jpeg);
            (void)phone.file(phone.folder(card, "DCIM"), "A.JPG", jpeg);
        }
        REQUIRE(phone.becomes_available());
        CHECK(phone.paths() == std::vector<std::string>{"Carte 1/DCIM/A.JPG", "Carte 2/DCIM/A.JPG"});
    }
}

TEST_CASE("rien n'attend le fil principal")
{
    // La fenêtre se ferme : elle attend la fin du travail sans plus rien
    // recevoir de macOS.
    @autoreleasepool {
        Phone phone;
        SECTION("pendant une lecture")
        {
            REQUIRE(phone.becomes_available());
            std::string content;
            std::jthread([&] {
                std::vector<std::byte> buffer(100);
                std::error_code error;
                const auto count = phone.source->read_range(path, 0, buffer, error);
                content.assign(reinterpret_cast<const char*>(buffer.data()), count);
            }).join();
            CHECK(content == jpeg);
        }
        SECTION("pendant qu'on attend l'appareil")
        {
            const auto start = std::chrono::steady_clock::now();
            std::stop_source stop;
            std::jthread waiting([&] {
                PatientSource patient(*phone.source, stop.get_token(), {}, {5ms, 5ms});
                CHECK_FALSE(patient.is_available());
            });
            std::this_thread::sleep_for(50ms);
            stop.request_stop();
            waiting.join();
            CHECK(std::chrono::steady_clock::now() - start < 1500ms);
        }
    }
}

TEST_CASE("tout ce que macOS prete lui est rendu")
{
    const int before = alive;
    @autoreleasepool {
        Phone phone;
        REQUIRE(phone.becomes_available());
        CHECK(phone.paths() == std::vector{path});
        // Le premier objet de chaque niveau mène à la photo.
        auto session = phone.hub->connect(iphone);
        REQUIRE(session);
        std::string object;
        std::error_code error;
        for (int level = 0; level < 4; ++level)
            session->children(
                object,
                [&](const DeviceObject& child) {
                    object = child.id;
                    return false;
                },
                error);
        auto file = session->open(object);
        FakeCamera* camera = [phone.camera retain];
        session.reset();
        phone.source.reset();
        phone.hub.reset();
        pump(30ms);
        // Le fichier tient encore l'appareil.
        CHECK(camera->_closes == 0);
        CHECK(phone.read(*file, 0, 100, error) == jpeg);
        file.reset();
        pump(30ms);
        CHECK(camera->_closes == 1);
        [camera autorelease];
    }
    pump(30ms);
    CHECK(alive == before);
}

TEST_CASE("les appareils de macOS se listent")
{
    @autoreleasepool {
        IccCatalog catalog;
        pump(100ms);
        for (const auto& device : catalog.connected()) {
            CHECK_FALSE(device.id.empty());
            CHECK_FALSE(device.name.empty());
        }
        const auto source = catalog.open({"usb:0000:ABSENT", "Un appareil absent"});
        REQUIRE(source);
        CHECK_FALSE(source->is_available());
        // Les originaux sont demandés : rien à craindre d'un iPhone ici.
        CHECK_FALSE(source->may_convert_photos());
        CHECK_FALSE(source->is_preparing());
        std::error_code error;
        std::byte buffer[4]{};
        CHECK(source->read_range("Mémoire/DCIM/a.jpg", 0, buffer, error) == 0);
        CHECK(error == std::errc::no_such_device);
    }
}
