#include "core/icc_devices.hpp"

#include "core/icc_hub.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace transfertphoto {
namespace {

using Clock = std::chrono::steady_clock;

std::string text(NSString* string)
{
    const char* utf8 = [string UTF8String];
    return utf8 != nullptr ? utf8 : "";
}

// Dans le fil principal, tout de suite si j'y suis.
void on_main(dispatch_block_t work)
{
    if ([NSThread isMainThread])
        work();
    else
        dispatch_async(dispatch_get_main_queue(), work);
}

std::error_code no_such_device()
{
    return std::make_error_code(std::errc::no_such_device);
}

// Le même à chaque branchement : le numéro de série, avec le fabricant ; à
// défaut, ce que macOS a de plus stable.
ConnectedDevice identify(ICDevice* device)
{
    ConnectedDevice result;
    result.serial = text([device serialNumberString]);
    if (!result.serial.empty()) {
        std::array<char, 16> vendor{};
        std::snprintf(vendor.data(), vendor.size(), "%04X:", static_cast<unsigned>([device usbVendorID]) & 0xFFFFU);
        result.info.id = "usb:" + std::string(vendor.data()) + result.serial;
    } else if (const auto persistent = text([device persistentIDString]); !persistent.empty()) {
        result.info.id = "icc:" + persistent;
    } else {
        result.info.id = "icc:" + text([device UUIDString]);
    }
    result.info.name = text([device name]);
    if (result.info.name.empty())
        result.info.name = "Téléphone ou appareil photo";
    return result;
}

DeviceObject describe_item(ICCameraItem* item)
{
    DeviceObject object;
    object.name = text([item name]);
    object.folder = [item isKindOfClass:[ICCameraFolder class]];
    NSDate* date = [item modificationDate];
    if (!object.folder) {
        ICCameraFile* file = static_cast<ICCameraFile*>(item);
        if (object.name.empty())
            object.name = text([file originalFilename]);
        if ([file fileSize] >= 0)
            object.size = static_cast<std::uint64_t>([file fileSize]);
        if ([file fileModificationDate] != nil)
            date = [file fileModificationDate];
    }
    if (date == nil)
        date = [item creationDate];
    if (date != nil)
        object.modified = std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(
                std::chrono::duration<double>([date timeIntervalSince1970])));
    return object;
}

// La réponse à une question, écrite par le fil que macOS choisit. Partagée :
// elle peut arriver après qu'on a cessé de l'attendre.
struct Answer {
    Answer() = default;
    Answer(const Answer&) = delete;
    Answer& operator=(const Answer&) = delete;
    ~Answer() { [data release]; }

    void give(NSData* bytes, std::error_code failure)
    {
        {
            const std::lock_guard lock(mutex);
            data = [bytes retain];
            error = failure;
            done = true;
        }
        ready.notify_all();
    }

    std::mutex mutex;
    std::condition_variable ready;
    bool done = false;
    NSData* data = nil;
    std::error_code error;
};

} // namespace

// Un appareil, de son branchement à son débranchement : rebranché, c'en est un
// autre. Une session y va de son ouverture à sa fermeture.
class IccDevice final : public std::enable_shared_from_this<IccDevice> {
public:
    IccDevice(ICCameraDevice* camera, TransfertPhotoDeviceObserver* observer, ConnectedDevice identity,
              IccTiming timing)
        : timing_(timing), identity_(std::move(identity)), camera_([camera retain]), observer_([observer retain])
    {
    }

    ~IccDevice()
    {
        // Les objets d'ImageCaptureCore se libèrent dans son fil.
        ICCameraDevice* camera = camera_;
        TransfertPhotoDeviceObserver* observer = observer_;
        NSMutableArray* items = [[NSMutableArray alloc] init];
        for (auto& [id, node] : nodes_) {
            [items addObject:node.item];
            [node.item release];
        }
        const bool open = open_ && !gone_;
        on_main(^{
          if (open)
              [camera requestCloseSession];
          [camera setDelegate:nil];
          [items release];
          [camera release];
          [observer release];
        });
    }

    IccDevice(const IccDevice&) = delete;
    IccDevice& operator=(const IccDevice&) = delete;

    // --- Fil principal ---

    [[nodiscard]] bool is(ICDevice* device) const { return static_cast<ICDevice*>(camera_) == device; }

    // Relève l'état de l'appareil, et ouvre une session s'il n'y en a pas.
    void refresh()
    {
        const bool restricted = [camera_ isAccessRestrictedAppleDevice];
        const auto percent = static_cast<unsigned>([camera_ contentCatalogPercentCompleted]);
        const bool deletes =
            [[camera_ capabilities] containsObject:ICCameraDeviceCanDeleteOneFile] && ![camera_ isLocked];
        const auto now = Clock::now();
        bool to_open = false;
        bool unannounced = false;
        {
            const std::lock_guard lock(mutex_);
            if (gone_)
                return;
            set_restricted(restricted);
            if (percent != percent_)
                last_change_ = now;
            percent_ = percent;
            can_delete_ = deletes;
            to_open = !open_ && now >= next_try_;
            if (to_open)
                next_try_ = now + timing_.unanswered;
            // Tout est lu, et macOS ne l'a pas annoncé.
            unannounced = open_ && !catalogue_ && percent_ >= 100 && now - last_change_ >= timing_.stalled;
        }
        if (unannounced)
            catalogue_read();
        if (!to_open)
            return;
        [camera_ setDelegate:static_cast<id>(observer_)];
        // Les photos telles que l'iPhone les garde (HEIC, HEVC), non converties
        // pour l'occasion : sinon, aucun doublon ne se reconnaîtrait.
        [camera_ setMediaPresentation:ICMediaPresentationOriginalAssets];
        [camera_ requestOpenSession];
    }

    void session_opened(NSError* error)
    {
        const std::lock_guard lock(mutex_);
        if (error != nil) {
            next_try_ = Clock::now() + timing_.retry;
            return;
        }
        open_ = true;
        ++session_;
        last_change_ = Clock::now();
    }

    void session_closed()
    {
        const std::lock_guard lock(mutex_);
        close();
    }

    void removed()
    {
        const std::lock_guard lock(mutex_);
        close();
        gone_ = true;
    }

    void restriction_changed(bool restricted)
    {
        const std::lock_guard lock(mutex_);
        set_restricted(restricted);
    }

    void renamed(NSString* name)
    {
        const std::lock_guard lock(mutex_);
        if ([name length] > 0)
            identity_.info.name = text(name);
    }

    // macOS a fini de lire la liste des photos.
    void catalogue_read()
    {
        {
            const std::lock_guard lock(mutex_);
            catalogue_ = true;
            last_change_ = Clock::now();
        }
        walk();
    }

    void items_added()
    {
        {
            const std::lock_guard lock(mutex_);
            last_change_ = Clock::now();
            // Avant la fin de la lecture, tout se relira d'un coup.
            if (!catalogue_ || walk_planned_)
                return;
            walk_planned_ = true;
        }
        // Une annonce par photo, parfois : une seule relecture pour toutes.
        const auto self = shared_from_this();
        dispatch_async(dispatch_get_main_queue(), ^{
          self->walk();
        });
    }

    void items_removed(NSArray* items)
    {
        const std::lock_guard lock(mutex_);
        for (ICCameraItem* item in items) {
            if (const auto known = ids_.find(static_cast<const void*>(item)); known != ids_.end())
                forget(known->second);
        }
    }

    // --- N'importe quel fil ---

    [[nodiscard]] ConnectedDevice identity() const
    {
        const std::lock_guard lock(mutex_);
        return identity_;
    }

    // Une demande sans attente : sa réponse se verra au regard suivant.
    void ask_refresh()
    {
        const auto self = shared_from_this();
        on_main(^{
          self->refresh();
        });
    }

    [[nodiscard]] bool is_preparing()
    {
        const std::lock_guard lock(mutex_);
        return open_ && !restricted_ && !settled();
    }

    // Le numéro de la session, quand elle est prête.
    [[nodiscard]] std::optional<std::uint64_t> ready_session()
    {
        const std::lock_guard lock(mutex_);
        return open_ && !restricted_ && settled() ? std::optional(session_) : std::nullopt;
    }

    [[nodiscard]] bool is_alive(std::uint64_t session) const
    {
        const std::lock_guard lock(mutex_);
        return alive(session);
    }

    // Les enfants d'un objet, ou les mémoires.
    std::vector<DeviceObject> children(std::uint64_t session, const std::string& id, std::error_code& error) const
    {
        const std::lock_guard lock(mutex_);
        error = alive(session) ? std::error_code() : no_such_device();
        if (error)
            return {};
        if (id.empty()) {
            // macOS montre d'ordinaire le contenu de l'appareil sans dire de
            // quelle mémoire : j'en nomme une. S'il montre les mémoires, elles
            // se reconnaissent à leur DCIM.
            auto top = objects_in({});
            std::erase_if(top, [&](const DeviceObject& object) {
                return !object.folder || !std::ranges::any_of(objects_in(object.id), [](const DeviceObject& child) {
                    return child.folder && is_dcim(child.name);
                });
            });
            if (!top.empty())
                return top;
            DeviceObject memory;
            memory.id = whole_device;
            memory.name = "Mémoire";
            memory.folder = true;
            return {memory};
        }
        if (id != whole_device && !nodes_.contains(id)) {
            error = std::make_error_code(std::errc::no_such_file_or_directory);
            return {};
        }
        return objects_in(id == whole_device ? std::string() : id);
    }

    std::optional<DeviceObject> describe(std::uint64_t session, const std::string& id, std::error_code& error) const
    {
        const std::lock_guard lock(mutex_);
        const auto* node = reach(session, id, error);
        return node != nullptr ? std::optional(node->object) : std::nullopt;
    }

    // « key », et non « id » : ce nom-là est un type en Objective-C.
    //
    // Lit une partie du tampon, d'une seule question. Rend une erreur plutôt
    // que rien avant la fin du fichier. Juste à la fin, ne demande s'il y a une
    // suite qu'avec beyond.
    std::size_t read(std::uint64_t session, const std::string& key, std::uint64_t offset, std::span<std::byte> buffer,
                     bool beyond, std::error_code& error)
    {
        std::uint64_t size = 0;
        ICCameraFile* file = nil;
        {
            const std::lock_guard lock(mutex_);
            const auto* node = reach(session, key, error);
            if (node == nullptr)
                return 0;
            if (node->object.folder) {
                error = std::make_error_code(std::errc::is_a_directory);
                return 0;
            }
            size = node->object.size.value_or(0);
            file = static_cast<ICCameraFile*>([node->item retain]);
        }
        // Une lecture ne passe pas la taille annoncée. Qui lit juste après elle
        // pose la question quand même : un fichier plus long que prévu ne doit
        // pas se copier tronqué. Là, une erreur veut dire que c'est bien la fin.
        const bool at_end = offset == size;
        std::size_t wanted = buffer.size();
        if (!at_end || !beyond)
            wanted = offset > size ? 0 : static_cast<std::size_t>(std::min<std::uint64_t>(wanted, size - offset));
        if (wanted == 0) {
            [file release];
            return 0;
        }

        const auto answer = std::make_shared<Answer>();
        @autoreleasepool {
            [file requestReadDataAtOffset:static_cast<off_t>(offset)
                                   length:static_cast<off_t>(wanted)
                               completion:^(NSData* data, NSError* failure) {
                                 answer->give(data, failure == nil ? std::error_code()
                                                                   : std::make_error_code(std::errc::io_error));
                               }];
        }
        [file release];
        error = wait(session, *answer);
        std::size_t count = 0;
        if (!error) {
            const std::lock_guard lock(answer->mutex);
            count = std::min<std::size_t>([answer->data length], wanted);
            if (count > 0)
                std::memcpy(buffer.data(), [answer->data bytes], count);
        }
        if (at_end) {
            if (error == std::errc::io_error)
                error.clear();
        } else if (!error && count == 0) {
            error = std::make_error_code(std::errc::io_error);
        }
        return count;
    }

    std::error_code remove(std::uint64_t session, const std::string& key)
    {
        ICCameraItem* item = nil;
        {
            const std::lock_guard lock(mutex_);
            std::error_code error;
            const auto* node = reach(session, key, error);
            if (node == nullptr)
                return error;
            if (!can_delete_)
                return std::make_error_code(std::errc::operation_not_supported);
            item = [node->item retain];
        }
        const auto answer = std::make_shared<Answer>();
        const auto refusal = std::make_shared<Answer>();
        @autoreleasepool {
            [camera_ requestDeleteFiles:[NSArray arrayWithObject:item]
                deleteFailed:^(NSDictionary<NSString*, ICCameraItem*>* failures) {
                  const bool read_only = [failures objectForKey:ICDeleteErrorReadOnly] != nil;
                  refusal->give(nil, std::make_error_code(read_only ? std::errc::operation_not_supported
                                                                    : std::errc::io_error));
                }
                completion:^(NSDictionary<NSString*, NSArray<ICCameraItem*>*>* result, NSError* failure) {
                  const bool refused = failure != nil || [[result objectForKey:ICDeleteFailed] count] > 0
                                       || [[result objectForKey:ICDeleteCanceled] count] > 0;
                  answer->give(nil, refused ? std::make_error_code(std::errc::io_error) : std::error_code());
                }];
        }
        [item release];
        auto error = wait(session, *answer);
        {
            const std::lock_guard lock(refusal->mutex);
            if (refusal->done && error != std::errc::no_such_device)
                error = refusal->error;
        }
        if (!error) {
            const std::lock_guard lock(mutex_);
            forget(key);
        }
        return error;
    }

private:
    // Le contenu de l'appareil, quand macOS ne nomme pas ses mémoires.
    static constexpr const char* whole_device = "tout";

    struct Node {
        DeviceObject object;
        std::string parent;
        ICCameraItem* item = nil;
    };

    // Ces fonctions-ci s'appellent sous mutex_.

    [[nodiscard]] bool alive(std::uint64_t session) const
    {
        return !gone_ && open_ && !restricted_ && session == session_;
    }

    // Une fois prête, une liste le reste : une photo prise ensuite s'ajoute.
    [[nodiscard]] bool settled()
    {
        if (!settled_ && catalogue_)
            settled_ = Clock::now() - last_change_ >= (percent_ >= 100 ? timing_.quiet : timing_.stalled);
        return settled_;
    }

    void set_restricted(bool restricted)
    {
        if (restricted == restricted_)
            return;
        restricted_ = restricted;
        // Déverrouillé, il montrera peut-être davantage. Et ce qu'on y lisait
        // avant ne vaut plus.
        settled_ = false;
        last_change_ = Clock::now();
        ++session_;
    }

    void close()
    {
        while (!nodes_.empty())
            forget(nodes_.begin()->first);
        open_ = false;
        catalogue_ = false;
        settled_ = false;
        percent_ = 0;
        next_try_ = Clock::now() + timing_.retry;
    }

    [[nodiscard]] const Node* reach(std::uint64_t session, const std::string& id, std::error_code& error) const
    {
        const auto found = nodes_.find(id);
        error.clear();
        if (!alive(session))
            error = no_such_device();
        else if (found == nodes_.end())
            error = std::make_error_code(std::errc::no_such_file_or_directory);
        return error ? nullptr : &found->second;
    }

    [[nodiscard]] std::vector<DeviceObject> objects_in(const std::string& parent) const
    {
        std::vector<DeviceObject> objects;
        const auto children = children_.find(parent);
        if (children == children_.end())
            return objects;
        for (const auto& id : children->second)
            objects.push_back(nodes_.at(id).object);
        return objects;
    }

    void forget(const std::string& id)
    {
        const auto found = nodes_.find(id);
        if (found == nodes_.end())
            return;
        // Une copie : forget() d'un enfant modifie cette liste.
        if (const auto inside = children_.find(id); inside != children_.end()) {
            const auto ids = inside->second;
            for (const auto& child : ids)
                forget(child);
            children_.erase(id);
        }
        std::erase(children_[found->second.parent], id);
        ids_.erase(static_cast<const void*>(found->second.item));
        ICCameraItem* item = found->second.item;
        nodes_.erase(found);
        on_main(^{
          [item release];
        });
    }

    // Relit tout ce que montre l'appareil, et ajoute ce qui est nouveau. Fil
    // principal, sans mutex_ pendant les questions à macOS.
    void walk()
    {
        struct Seen {
            ICCameraItem* item;
            ICCameraItem* parent;
            DeviceObject object;
        };
        std::vector<Seen> seen;
        {
            const std::lock_guard lock(mutex_);
            walk_planned_ = false;
            if (gone_ || !open_)
                return;
        }
        std::vector<std::pair<NSArray*, ICCameraItem*>> pending{{[camera_ contents], nil}};
        while (!pending.empty()) {
            const auto [items, parent] = pending.back();
            pending.pop_back();
            std::unordered_set<std::string> names;
            for (ICCameraItem* item in items) {
                seen.push_back({item, parent, describe_item(item)});
                names.insert(seen.back().object.name);
                if (seen.back().object.folder)
                    pending.emplace_back([static_cast<ICCameraFolder*>(item) contents], item);
            }
            // macOS ne promet que les photos, vidéos et sons ; les retouches et
            // les XMP se trouvent parfois à côté de leur photo seulement.
            for (ICCameraItem* item in items) {
                if ([item isKindOfClass:[ICCameraFolder class]])
                    continue;
                for (ICCameraItem* sidecar in [static_cast<ICCameraFile*>(item) sidecarFiles]) {
                    auto object = describe_item(sidecar);
                    if (!object.folder && names.insert(object.name).second)
                        seen.push_back({sidecar, parent, std::move(object)});
                }
            }
        }

        const std::lock_guard lock(mutex_);
        for (auto& [item, parent, object] : seen) {
            if (ids_.contains(static_cast<const void*>(item)))
                continue;
            const auto above = parent == nil ? ids_.end() : ids_.find(static_cast<const void*>(parent));
            if (parent != nil && above == ids_.end())
                continue;
            object.id = "i" + std::to_string(++last_id_);
            const auto parent_id = parent == nil ? std::string() : above->second;
            ids_.emplace(static_cast<const void*>(item), object.id);
            children_[parent_id].push_back(object.id);
            const auto id = object.id;
            nodes_.emplace(id, Node{std::move(object), parent_id, [item retain]});
        }
    }

    // Attend la réponse, sauf si l'appareil s'en va. Jamais le fil principal.
    std::error_code wait(std::uint64_t session, Answer& answer) const
    {
        const auto deadline = Clock::now() + timing_.answer;
        std::unique_lock lock(answer.mutex);
        while (!answer.ready.wait_for(lock, std::chrono::milliseconds(100), [&] { return answer.done; })) {
            if (!is_alive(session))
                return no_such_device();
            if (Clock::now() >= deadline)
                return std::make_error_code(std::errc::timed_out);
        }
        return answer.error;
    }

    const IccTiming timing_;
    mutable std::mutex mutex_;
    ConnectedDevice identity_;
    ICCameraDevice* const camera_;
    TransfertPhotoDeviceObserver* const observer_;

    bool gone_ = false;
    bool open_ = false;
    bool restricted_ = false; // verrouillé, ou pas encore autorisé
    bool catalogue_ = false;
    bool settled_ = false;
    bool walk_planned_ = false;
    bool can_delete_ = false;
    unsigned percent_ = 0;
    std::uint64_t session_ = 0;
    Clock::time_point last_change_{};
    Clock::time_point next_try_{};

    std::unordered_map<std::string, Node> nodes_;
    std::unordered_map<std::string, std::vector<std::string>> children_;
    std::unordered_map<const void*, std::string> ids_; // par objet d'ImageCaptureCore
    std::uint64_t last_id_ = 0;
};

namespace {

class IccSession final : public DeviceSession {
public:
    IccSession(std::shared_ptr<IccDevice> device, std::uint64_t number) : device_(std::move(device)), number_(number) {}

    void children(std::string_view id, const std::function<bool(DeviceObject)>& on_object,
                  std::error_code& error) override
    {
        for (auto& object : device_->children(number_, std::string(id), error)) {
            if (!on_object(std::move(object)))
                return;
        }
    }

    std::optional<DeviceObject> describe(std::string_view id, std::error_code& error) override
    {
        return device_->describe(number_, std::string(id), error);
    }

    std::unique_ptr<SourceFile> open(std::string_view id) override
    {
        return std::make_unique<File>(device_, number_, id);
    }

    std::error_code remove(std::string_view id) override { return device_->remove(number_, std::string(id)); }

private:
    class File final : public SourceFile {
    public:
        File(std::shared_ptr<IccDevice> device, std::uint64_t number, std::string_view id)
            : device_(std::move(device)), number_(number), id_(id)
        {
        }

        std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
        {
            error.clear();
            std::size_t count = 0;
            while (count < buffer.size()) {
                const auto got = device_->read(number_, id_, offset + count, buffer.subspan(count), count == 0, error);
                if (error)
                    return 0;
                if (got == 0)
                    break;
                count += got;
            }
            return count;
        }

    private:
        std::shared_ptr<IccDevice> device_;
        std::uint64_t number_;
        std::string id_;
    };

    std::shared_ptr<IccDevice> device_;
    std::uint64_t number_;
};

class IccConnector final : public DeviceConnector {
public:
    IccConnector(std::shared_ptr<IccHub> hub, std::string id) : hub_(std::move(hub)), id_(std::move(id)) {}

    bool is_present() const override { return hub_->is_present(id_); }
    bool is_preparing() const override { return hub_->is_preparing(id_); }
    std::shared_ptr<DeviceSession> connect() override { return hub_->connect(id_); }

private:
    std::shared_ptr<IccHub> hub_;
    std::string id_;
};

} // namespace
} // namespace transfertphoto

using transfertphoto::IccHub;

// Reçoit les annonces de macOS. Un fichier par rôle n'apporterait rien : tout
// est relayé à l'IccDevice concerné, s'il est encore là.
@interface TransfertPhotoDeviceObserver : NSObject <ICDeviceBrowserDelegate, ICCameraDeviceDelegate> {
    std::weak_ptr<IccHub> _hub;
}
- (instancetype)initWithHub:(std::weak_ptr<IccHub>)hub;
@end

@implementation TransfertPhotoDeviceObserver

- (instancetype)initWithHub:(std::weak_ptr<IccHub>)hub
{
    self = [super init];
    if (self != nil)
        _hub = std::move(hub);
    return self;
}

- (std::shared_ptr<transfertphoto::IccDevice>)known:(ICDevice*)device
{
    const auto hub = _hub.lock();
    return hub ? hub->find(device) : nullptr;
}

- (void)deviceBrowser:(ICDeviceBrowser*)browser didAddDevice:(ICDevice*)device moreComing:(BOOL)moreComing
{
    (void)browser;
    (void)moreComing;
    if (const auto hub = _hub.lock())
        hub->device_added(device);
}

- (void)deviceBrowser:(ICDeviceBrowser*)browser didRemoveDevice:(ICDevice*)device moreGoing:(BOOL)moreGoing
{
    (void)browser;
    (void)moreGoing;
    if (const auto hub = _hub.lock())
        hub->device_removed(device);
}

- (void)deviceBrowser:(ICDeviceBrowser*)browser deviceDidChangeName:(ICDevice*)device
{
    (void)browser;
    if (const auto known = [self known:device])
        known->renamed([device name]);
}

- (void)didRemoveDevice:(ICDevice*)device
{
    if (const auto hub = _hub.lock())
        hub->device_removed(device);
}

- (void)device:(ICDevice*)device didOpenSessionWithError:(NSError*)error
{
    if (const auto known = [self known:device])
        known->session_opened(error);
}

- (void)device:(ICDevice*)device didCloseSessionWithError:(NSError*)error
{
    (void)error;
    if (const auto known = [self known:device])
        known->session_closed();
}

- (void)deviceDidBecomeReadyWithCompleteContentCatalog:(ICCameraDevice*)device
{
    if (const auto known = [self known:device]) {
        known->refresh();
        known->catalogue_read();
    }
}

- (void)cameraDevice:(ICCameraDevice*)camera didAddItems:(NSArray<ICCameraItem*>*)items
{
    (void)items;
    if (const auto known = [self known:camera])
        known->items_added();
}

- (void)cameraDevice:(ICCameraDevice*)camera didRemoveItems:(NSArray<ICCameraItem*>*)items
{
    if (const auto known = [self known:camera])
        known->items_removed(items);
}

- (void)cameraDevice:(ICCameraDevice*)camera didRenameItems:(NSArray<ICCameraItem*>*)items
{
    // Ôtés puis relus, sous leur nouveau nom.
    if (const auto known = [self known:camera]) {
        known->items_removed(items);
        known->items_added();
    }
}

- (void)cameraDeviceDidChangeCapability:(ICCameraDevice*)camera
{
    if (const auto known = [self known:camera])
        known->refresh();
}

- (void)cameraDeviceDidEnableAccessRestriction:(ICDevice*)device
{
    if (const auto known = [self known:device])
        known->restriction_changed(true);
}

- (void)cameraDeviceDidRemoveAccessRestriction:(ICDevice*)device
{
    if (const auto known = [self known:device]) {
        known->restriction_changed(false);
        known->items_added();
    }
}

// Exigées par le protocole, sans emploi ici.

- (void)cameraDevice:(ICCameraDevice*)camera
    didReceiveThumbnail:(CGImageRef)thumbnail
                forItem:(ICCameraItem*)item
                  error:(NSError*)error
{
    (void)camera;
    (void)thumbnail;
    (void)item;
    (void)error;
}

- (void)cameraDevice:(ICCameraDevice*)camera
    didReceiveMetadata:(NSDictionary*)metadata
               forItem:(ICCameraItem*)item
                 error:(NSError*)error
{
    (void)camera;
    (void)metadata;
    (void)item;
    (void)error;
}

- (void)cameraDevice:(ICCameraDevice*)camera didReceivePTPEvent:(NSData*)eventData
{
    (void)camera;
    (void)eventData;
}

@end

namespace transfertphoto {

IccHub::IccHub(IccTiming timing) : timing_(timing) {}

IccHub::~IccHub()
{
    ICDeviceBrowser* browser = browser_;
    TransfertPhotoDeviceObserver* observer = observer_;
    on_main(^{
      [browser setDelegate:nil];
      [browser stop];
      [browser release];
      [observer release];
    });
}

void IccHub::browse()
{
    browser_ = [[ICDeviceBrowser alloc] init];
    // Branchés à cette machine seulement ; ni scanners, ni réseau.
    [browser_ setBrowsedDeviceTypeMask:static_cast<ICDeviceTypeMask>(
                                           static_cast<NSUInteger>(ICDeviceTypeMaskCamera)
                                           | static_cast<NSUInteger>(ICDeviceLocationTypeMaskLocal))];
    if (observer_ == nil)
        observer_ = [[TransfertPhotoDeviceObserver alloc] initWithHub:weak_from_this()];
    [browser_ setDelegate:observer_];
    [browser_ start];
}

void IccHub::device_added(ICDevice* device)
{
    // Une clé ou une carte a un point de montage : c'est un dossier.
    if (([device type] & ICDeviceTypeCamera) == 0
        || [[device transportType] isEqualToString:ICTransportTypeMassStorage] || find(device))
        return;
    if (observer_ == nil)
        observer_ = [[TransfertPhotoDeviceObserver alloc] initWithHub:weak_from_this()];
    auto added = std::make_shared<IccDevice>(static_cast<ICCameraDevice*>(device), observer_, identify(device),
                                             timing_);
    const std::lock_guard lock(mutex_);
    devices_.push_back(std::move(added));
}

void IccHub::device_removed(ICDevice* device)
{
    const auto gone = find(device);
    if (!gone)
        return;
    {
        const std::lock_guard lock(mutex_);
        std::erase(devices_, gone);
    }
    gone->removed();
}

std::shared_ptr<IccDevice> IccHub::find(ICDevice* device) const
{
    const std::lock_guard lock(mutex_);
    const auto found = std::ranges::find_if(devices_, [&](const auto& known) { return known->is(device); });
    return found == devices_.end() ? nullptr : *found;
}

std::shared_ptr<IccDevice> IccHub::find(const std::string& id) const
{
    const std::lock_guard lock(mutex_);
    const auto found = std::ranges::find_if(devices_, [&](const auto& known) { return known->identity().info.id == id; });
    return found == devices_.end() ? nullptr : *found;
}

std::vector<DeviceInfo> IccHub::connected() const
{
    std::vector<ConnectedDevice> found;
    const std::lock_guard lock(mutex_);
    for (const auto& device : devices_)
        found.push_back(device->identity());
    return devices_to_show(found);
}

bool IccHub::is_present(const std::string& id) const
{
    return find(id) != nullptr;
}

bool IccHub::is_preparing(const std::string& id) const
{
    const auto device = find(id);
    return device && device->is_preparing();
}

std::shared_ptr<DeviceSession> IccHub::connect(const std::string& id)
{
    const auto device = find(id);
    if (!device)
        return nullptr;
    device->ask_refresh();
    const auto session = device->ready_session();
    return session ? std::make_shared<IccSession>(device, *session) : nullptr;
}

IccCatalog::IccCatalog() : hub_(std::make_shared<IccHub>())
{
    hub_->browse();
}

IccCatalog::~IccCatalog() = default;

std::vector<DeviceInfo> IccCatalog::connected()
{
    return hub_->connected();
}

std::unique_ptr<Source> IccCatalog::open(const DeviceInfo& device)
{
    // Commence sans attendre : la liste d'un gros téléphone prend du temps.
    (void)hub_->connect(device.id);
    return std::make_unique<ObjectSource>(std::make_unique<IccConnector>(hub_, device.id), device.name);
}

} // namespace transfertphoto
