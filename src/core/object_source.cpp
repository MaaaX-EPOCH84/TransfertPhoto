#include "core/object_source.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace transfertphoto {
namespace {

std::error_code no_such_device()
{
    return std::make_error_code(std::errc::no_such_device);
}

std::error_code no_such_file()
{
    return std::make_error_code(std::errc::no_such_file_or_directory);
}

// Un nom que Windows accepte. Un « : » surtout ne doit pas passer : il y
// désigne un flux caché d'un autre fichier.
std::string usable_name(std::string_view name)
{
    std::string result(name);
    for (auto& c : result) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
            c = '_';
    }
    if (result.empty())
        return "_";
    // Windows laisse tomber un point ou un blanc final.
    if (result.back() == '.' || result.back() == ' ')
        result.back() = '_';
    return result;
}

std::string numbered(const std::string& name, unsigned number)
{
    const auto dot = name.rfind('.');
    const auto end = dot == std::string::npos || dot == 0 ? name.size() : dot;
    return name.substr(0, end) + " (" + std::to_string(number) + ")" + name.substr(end);
}

} // namespace

bool is_dcim(std::string_view name)
{
    constexpr std::string_view dcim = "dcim";
    return std::ranges::equal(name, dcim, {},
                              [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
}

// Une connexion, et ce qu'on y a déjà vu. Les identifiants ne valent rien dans
// une autre : tout part avec elle.
struct ObjectSource::Connection {
    explicit Connection(std::shared_ptr<DeviceSession> opened) : session(std::move(opened)) {}

    std::optional<DeviceObject> find(const std::string& path)
    {
        const std::lock_guard lock(mutex);
        const auto found = known.find(path);
        return found == known.end() ? std::nullopt : std::optional(found->second);
    }

    const std::shared_ptr<DeviceSession> session;
    std::mutex mutex;
    std::unordered_map<std::string, DeviceObject> known; // par chemin
    std::unordered_set<std::string> listed;              // dossiers lus en entier
};

class ObjectSource::ObjectFile final : public SourceFile {
public:
    ObjectFile(ObjectSource& owner, std::string_view relative_path) : owner_(owner), path_(relative_path) {}

    std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
    {
        error.clear();
        if (!connection_)
            connection_ = owner_.reach().connection;
        if (!connection_ || !owner_.is_current(connection_)) {
            error = no_such_device();
            return 0;
        }
        if (!file_) {
            const auto object = resolve(*connection_, path_, error);
            if (!error && object->folder)
                error = std::make_error_code(std::errc::is_a_directory);
            if (error) {
                error = owner_.explain(connection_, error);
                return 0;
            }
            file_ = connection_->session->open(object->id);
        }
        const auto count = file_->read(offset, buffer, error);
        if (!error)
            return count;
        file_.reset();
        error = owner_.explain(connection_, error);
        return 0;
    }

private:
    ObjectSource& owner_;
    std::string path_;
    ConnectionPtr connection_;
    std::unique_ptr<SourceFile> file_;
};

ObjectSource::ObjectSource(std::unique_ptr<DeviceConnector> connector, std::string name)
    : connector_(std::move(connector)), name_(std::move(name))
{
}

ObjectSource::~ObjectSource() = default;

ObjectSource::Reached ObjectSource::reach() const
{
    const std::lock_guard lock(mutex_);
    Reached reached;
    if (!connection_) {
        auto session = connector_->connect();
        if (!session)
            return reached;
        connection_ = std::make_shared<Connection>(std::move(session));
        ++connections_;
        reached.opened_now = true;
        reached.came_back = connections_ > 1;
    }
    reached.connection = connection_;
    return reached;
}

bool ObjectSource::is_current(const ConnectionPtr& connection) const
{
    const std::lock_guard lock(mutex_);
    return connection_ == connection;
}

void ObjectSource::drop(const ConnectionPtr& connection) const
{
    const std::lock_guard lock(mutex_);
    if (connection_ == connection)
        connection_.reset();
}

std::uint64_t ObjectSource::return_count() const
{
    const std::lock_guard lock(mutex_);
    return connections_ > 1 ? connections_ - 1 : 0;
}

bool ObjectSource::responds(const Connection& connection) const
{
    if (!connector_->is_present())
        return false;
    std::error_code error;
    std::vector<std::string> storages;
    connection.session->children(
        {},
        [&](const DeviceObject& storage) {
            storages.push_back(storage.id);
            return true;
        },
        error);
    // Verrouillé, un téléphone ne montre aucune mémoire, ou des mémoires vides.
    return std::ranges::any_of(storages, [&](const std::string& storage) {
        bool something = false;
        connection.session->children(
            storage,
            [&](const DeviceObject&) {
                something = true;
                return false;
            },
            error);
        return something;
    });
}

std::error_code ObjectSource::explain(const ConnectionPtr& connection, std::error_code error) const
{
    if (is_current(connection) && responds(*connection))
        return error;
    drop(connection);
    return no_such_device();
}

bool ObjectSource::is_available() const
{
    for (;;) {
        const auto reached = reach();
        if (!reached.connection)
            return false;
        if (responds(*reached.connection))
            return true;
        // Une connexion d'avant un débranchement ne revient pas : une neuve
        // dira si l'appareil est là. Neuve et muette, il ne l'est pas.
        drop(reached.connection);
        if (reached.opened_now)
            return false;
    }
}

void ObjectSource::list(Connection& connection, const std::string& folder, const OnChild& on_child,
                        std::error_code& error)
{
    std::string id;
    if (!folder.empty()) {
        const auto object = connection.find(folder);
        if (!object) {
            error = no_such_file();
            return;
        }
        id = object->id;
    }

    bool whole = true;
    std::unordered_set<std::string> taken;
    connection.session->children(
        id,
        [&](const DeviceObject& object) {
            const auto wanted = usable_name(object.name);
            auto name = wanted;
            for (unsigned number = 2; !taken.insert(name).second; ++number)
                name = numbered(wanted, number);
            const auto path = folder.empty() ? name : folder + '/' + name;
            {
                const std::lock_guard lock(connection.mutex);
                connection.known.insert_or_assign(path, object);
            }
            whole = on_child(path, object);
            return whole;
        },
        error);
    if (whole && !error) {
        const std::lock_guard lock(connection.mutex);
        connection.listed.insert(folder);
    }
}

std::optional<DeviceObject> ObjectSource::resolve(Connection& connection, const std::string& path,
                                                  std::error_code& error)
{
    error.clear();
    if (auto object = connection.find(path))
        return object;

    // Un chemin d'avant un débranchement : je relis les dossiers qui y mènent.
    std::string folder;
    for (std::size_t start = 0;;) {
        const auto slash = path.find('/', start);
        const auto step = path.substr(0, slash);
        if (!connection.find(step)) {
            const bool listed = [&] {
                const std::lock_guard lock(connection.mutex);
                return connection.listed.contains(folder);
            }();
            if (!listed)
                list(connection, folder, [](const std::string&, const DeviceObject&) { return true; }, error);
            if (!connection.find(step)) {
                if (!error)
                    error = no_such_file();
                return std::nullopt;
            }
            error.clear();
        }
        if (slash == std::string::npos)
            return connection.find(path);
        folder = step;
        start = slash + 1;
    }
}

ScanResult ObjectSource::scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop)
{
    ScanResult result;
    const auto connection = is_available() ? reach().connection : nullptr;
    if (!connection) {
        result.outcome = ScanOutcome::source_unavailable;
        return result;
    }

    struct Folder {
        std::string path;
        bool hidden = false;
    };
    const auto stopped = [&] {
        if (stop.stop_requested())
            result.outcome = ScanOutcome::interrupted;
        return result.outcome != ScanOutcome::completed;
    };
    // Lit un dossier ; faux s'il faut tout arrêter.
    const auto read_folder = [&](const std::string& path, std::vector<SourceError>& errors, const OnChild& on_child) {
        std::error_code error;
        list(*connection, path,
             [&](const std::string& child, const DeviceObject& object) { return !stopped() && on_child(child, object); },
             error);
        if (stopped())
            return false;
        if (error) {
            error = explain(connection, error);
            if (error == std::errc::no_such_device) {
                result.outcome = ScanOutcome::source_unavailable;
                return false;
            }
            errors.push_back({path, error});
        }
        return true;
    };

    std::vector<Folder> storages;
    std::vector<Folder> pending;
    std::vector<SourceError> errors;
    if (!read_folder({}, errors, [&](const std::string& path, const DeviceObject&) {
            storages.push_back({path});
            return true;
        }))
        return result;
    for (const auto& storage : storages) {
        if (!read_folder(storage.path, errors, [&](const std::string& path, const DeviceObject& object) {
                if (object.folder && is_dcim(object.name))
                    pending.push_back({path});
                return true;
            }))
            return result;
    }
    if (pending.empty())
        pending = storages; // et leurs erreurs reviendront d'elles-mêmes
    else
        result.errors = std::move(errors);

    while (!pending.empty()) {
        const auto folder = std::move(pending.back());
        pending.pop_back();
        const bool goes_on =
            read_folder(folder.path, result.errors, [&](const std::string& path, const DeviceObject& object) {
                const bool hidden = folder.hidden || object.hidden;
                if (object.folder) {
                    pending.push_back({path, hidden});
                } else if (!object.size) {
                    // Sans taille, ni doublon ni copie sûre.
                    result.errors.push_back({path, std::make_error_code(std::errc::io_error)});
                } else {
                    on_entry({path, *object.size, object.modified, hidden});
                }
                return true;
            });
        if (!goes_on)
            return result;
    }

    // Débranché vers la fin, l'appareil a pu ne montrer que des dossiers vides.
    if (explain(connection, {}))
        result.outcome = ScanOutcome::source_unavailable;
    return result;
}

std::size_t ObjectSource::read_range(std::string_view relative_path, std::uint64_t offset,
                                     std::span<std::byte> buffer, std::error_code& error)
{
    return ObjectFile(*this, relative_path).read(offset, buffer, error);
}

std::unique_ptr<SourceFile> ObjectSource::open_file(std::string_view relative_path)
{
    return std::make_unique<ObjectFile>(*this, relative_path);
}

std::error_code ObjectSource::remove_permanently(std::string_view relative_path)
{
    const std::string path(relative_path);
    const auto reached = reach();
    // Revenu à l'instant, l'appareil n'a peut-être plus le même fichier sous ce
    // nom : à l'appelant de le vérifier, il voit que return_count() a changé.
    if (!reached.connection || reached.came_back)
        return no_such_device();
    const auto& connection = reached.connection;

    std::error_code error;
    const auto object = resolve(*connection, path, error);
    if (!object)
        return explain(connection, error);

    // La suppression est définitive et ne connaît que l'identifiant : je
    // regarde ce qu'il désigne maintenant. Une carte changée dans l'appareil
    // photo, et c'est un autre fichier.
    const auto now = connection->session->describe(object->id, error);
    if (!now)
        return explain(connection, error);
    if (now->folder || now->name != object->name || now->size != object->size) {
        drop(connection);
        return no_such_device();
    }

    error = connection->session->remove(object->id);
    if (error)
        return explain(connection, error);
    const std::lock_guard lock(connection->mutex);
    connection->known.erase(path);
    return {};
}

} // namespace transfertphoto
