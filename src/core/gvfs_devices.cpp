#include "core/gvfs_devices.hpp"

#include "core/directory_source.hpp"
#include "core/trash.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unistd.h>
#include <utility>

namespace fs = std::filesystem;

namespace transfertphoto {
namespace {

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same_ignoring_case(std::string_view a, std::string_view b)
{
    return std::ranges::equal(a, b, {}, lower, lower);
}

bool starts_with_ignoring_case(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && same_ignoring_case(text.substr(0, prefix.size()), prefix);
}

int hex_digit(char c)
{
    c = lower(c);
    if (c >= '0' && c <= '9')
        return c - '0';
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// GVFS échappe les valeurs comme dans une URI.
std::string unescape(std::string_view text)
{
    std::string plain;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex_digit(text[i + 1]) >= 0 && hex_digit(text[i + 2]) >= 0) {
            plain += static_cast<char>(hex_digit(text[i + 1]) * 16 + hex_digit(text[i + 2]));
            i += 2;
        } else {
            plain += text[i];
        }
    }
    return plain;
}

enum class MountKind { mtp, gphoto2, afc };

struct DeviceMount {
    MountKind kind;
    std::string host;
};

// Ce que dit le nom d'un dossier de montage, ou rien si ce n'est pas celui
// d'un appareil : partage réseau, archive, documents des applications d'un
// iPhone (afc avec un numéro de port).
std::optional<DeviceMount> parse_mount(std::string_view name)
{
    const auto colon = name.find(':');
    if (colon == std::string_view::npos || name.find('/') != std::string_view::npos)
        return std::nullopt;

    DeviceMount mount{};
    const auto type = name.substr(0, colon);
    if (type == "mtp")
        mount.kind = MountKind::mtp;
    else if (type == "gphoto2")
        mount.kind = MountKind::gphoto2;
    else if (type == "afc")
        mount.kind = MountKind::afc;
    else
        return std::nullopt;

    constexpr std::string_view key = "host=";
    const auto spec = name.substr(colon + 1);
    if (!spec.starts_with(key) || spec.find(',') != std::string_view::npos)
        return std::nullopt;
    mount.host = unescape(spec.substr(key.size()));
    if (mount.host.empty())
        return std::nullopt;
    return mount;
}

// Le numéro de série tel qu'udev l'écrit, et GVFS après lui : blancs et
// caractères inhabituels remplacés par « _ ».
std::string udev_text(std::string_view text)
{
    std::string result;
    bool blank = false;
    for (const char c : text) {
        if (c == ' ' || (c >= '\t' && c <= '\r')) {
            blank = true;
            continue;
        }
        if (blank && !result.empty())
            result += '_';
        blank = false;
        const bool kept = (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z')
                          || static_cast<unsigned char>(c) >= 0x80
                          || std::string_view("#+-.:=@_").find(c) != std::string_view::npos;
        result += kept ? c : '_';
    }
    return result;
}

// Vrai si le nom que donne GVFS finit par ce numéro de série
// (« fabricant_modèle_série »).
bool ends_with_serial(std::string_view host, std::string_view serial)
{
    if (serial.empty() || host.size() < serial.size()
        || !same_ignoring_case(host.substr(host.size() - serial.size()), serial))
        return false;
    return host.size() == serial.size() || host[host.size() - serial.size() - 1] == '_';
}

// L'identifiant d'un iPhone récent porte un tiret que son numéro de série USB
// n'a pas.
std::string without_dashes(std::string_view text)
{
    std::string result(text);
    std::erase(result, '-');
    return result;
}

bool is_device(const DeviceMount& mount, std::string_view usb_serial)
{
    if (mount.kind == MountKind::afc)
        return !usb_serial.empty() && same_ignoring_case(without_dashes(mount.host), without_dashes(usb_serial));
    return ends_with_serial(mount.host, udev_text(usb_serial));
}

std::string read_line(const fs::path& file)
{
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    const auto last = line.find_last_not_of(" \t\r");
    line.erase(last == std::string::npos ? 0 : last + 1);
    return line;
}

std::string spaced(std::string text)
{
    std::ranges::replace(text, '_', ' ');
    return text;
}

// « Google Pixel 7 », « Canon Digital Camera » : le modèle annoncé par USB,
// précédé du premier mot du fabricant s'il ne commence pas déjà par lui.
std::string usb_name(const fs::path& device)
{
    const auto product = spaced(read_line(device / "product"));
    const auto vendor = spaced(read_line(device / "manufacturer"));
    const auto brand = vendor.substr(0, vendor.find(' '));
    if (product.empty() || brand.empty() || starts_with_ignoring_case(product, brand))
        return product;
    return brand + ' ' + product;
}

std::string name_of(const DeviceMount& mount, const fs::path& usb_devices)
{
    std::error_code error;
    fs::directory_iterator it(usb_devices, error);
    for (; !error && it != fs::directory_iterator(); it.increment(error)) {
        if (!is_device(mount, read_line(it->path() / "serial")))
            continue;
        if (auto name = usb_name(it->path()); !name.empty())
            return name;
    }
    return mount.kind == MountKind::afc ? "iPhone ou iPad" : spaced(mount.host);
}

// Un iPhone ou un iPad lu comme un appareil photo peut convertir ce qu'il
// envoie ; par afc, ce sont ses fichiers mêmes. GVFS commence le nom du montage
// par le fabricant, « Apple_Inc. ».
bool may_convert(const DeviceMount& mount)
{
    return mount.kind == MountKind::gphoto2 && starts_with_ignoring_case(mount.host, "Apple");
}

std::error_code no_such_device()
{
    return std::make_error_code(std::errc::no_such_device);
}

class GvfsSource final : public Source {
public:
    // Un montage vide est celui d'un appareil qui ne peut pas exister ici :
    // identité venue d'un autre système, réglages abîmés.
    GvfsSource(fs::path mount, std::string name, bool converting)
        : mount_(std::move(mount)), name_(std::move(name)), converting_(converting), files_(mount_)
    {
    }

    std::string display_name() const override { return name_; }

    // Un téléphone verrouillé, ou branché pour la seule charge, garde un montage
    // vide, sans erreur (GVFS 1.54, gvfsbackendmtp.c) : c'est un appareil
    // absent, pas un appareil sans photo.
    bool is_available() const override
    {
        if (!is_mounted())
            return false;
        std::error_code error;
        const fs::directory_iterator first(mount_, error);
        return !error && first != fs::directory_iterator();
    }

    ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop) override
    {
        ScanResult result;
        const auto directories = photo_directories(result, stop);
        for (const auto& directory : directories) {
            if (result.outcome != ScanOutcome::completed)
                return result;
            const auto prefix = directory.empty() ? std::string() : directory + '/';
            const auto part = DirectorySource(mount_ / directory)
                                  .scan(
                                      [&](const SourceEntry& entry) {
                                          auto file = entry;
                                          file.relative_path.insert(0, prefix);
                                          on_entry(file);
                                      },
                                      stop);
            result.outcome = part.outcome;
            for (const auto& [path, error] : part.errors)
                result.errors.push_back({path.empty() ? directory : prefix + path, error});
        }
        // Débranché pendant le parcours, un dossier peut paraître finir
        // normalement.
        if (result.outcome == ScanOutcome::completed && !is_available())
            result.outcome = ScanOutcome::source_unavailable;
        return result;
    }

    std::size_t read_range(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        return GvfsFile(*this, relative_path).read(offset, buffer, error);
    }

    std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override
    {
        return std::make_unique<GvfsFile>(*this, relative_path);
    }

    bool is_device() const override { return true; }

    bool may_convert_photos() const override { return converting_; }

    std::error_code remove_permanently(std::string_view relative_path) override
    {
        if (!is_mounted())
            return no_such_device();
        const auto error = files_.remove_permanently(relative_path);
        if (error && !is_available())
            return no_such_device();
        if (error == std::errc::read_only_file_system || error == std::errc::function_not_supported)
            return std::make_error_code(std::errc::operation_not_supported);
        return error;
    }

private:
    class GvfsFile final : public SourceFile {
    public:
        GvfsFile(GvfsSource& owner, std::string_view relative_path)
            : owner_(owner), file_(owner.files_.open_file(relative_path))
        {
        }

        std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
        {
            if (!owner_.is_mounted()) {
                error = no_such_device();
                return 0;
            }
            const auto count = file_->read(offset, buffer, error);
            if (error && !owner_.is_available())
                error = no_such_device();
            return count;
        }

    private:
        GvfsSource& owner_;
        std::unique_ptr<SourceFile> file_;
    };

    // Le montage existe : moins sûr que is_available(), mais sans rien demander
    // à l'appareil. Suffit avant une lecture, dont l'échec fera regarder mieux.
    bool is_mounted() const { return !mount_.empty() && files_.is_available(); }

    // Les dossiers DCIM, relatifs au montage : à la racine (iPhone), sinon dans
    // chaque mémoire (Android, appareil photo). À défaut, la racine elle-même.
    std::vector<std::string> photo_directories(ScanResult& result, const std::stop_token& stop) const
    {
        if (!is_available()) {
            result.outcome = ScanOutcome::source_unavailable;
            return {};
        }
        std::vector<std::string> found;
        std::vector<std::string> storages;
        std::vector<SourceError> errors;

        const auto look_into = [&](const std::string& directory, std::vector<std::string>* others) {
            std::error_code error;
            fs::directory_iterator it(mount_ / directory, error);
            for (; !error && it != fs::directory_iterator(); it.increment(error)) {
                if (stop.stop_requested()) {
                    result.outcome = ScanOutcome::interrupted;
                    return;
                }
                std::error_code status_error;
                if (!fs::is_directory(it->symlink_status(status_error)))
                    continue;
                const auto name = it->path().filename().string();
                const auto path = directory.empty() ? name : directory + '/' + name;
                if (same_ignoring_case(name, "DCIM"))
                    found.push_back(path);
                else if (others)
                    others->push_back(path);
            }
            if (error)
                errors.push_back({directory, error});
        };

        look_into({}, &storages);
        if (found.empty()) {
            for (const auto& storage : storages) {
                if (result.outcome != ScanOutcome::completed)
                    return {};
                look_into(storage, nullptr);
            }
        }
        if (result.outcome != ScanOutcome::completed)
            return {};
        // Sans DCIM, le parcours de tout l'appareil retombera sur ces erreurs.
        if (found.empty())
            return {std::string()};
        result.errors = std::move(errors);
        std::ranges::sort(found);
        return found;
    }

    fs::path mount_;
    std::string name_;
    bool converting_;
    DirectorySource files_;
};

fs::path user_mounts()
{
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime && *runtime)
        return fs::path(runtime) / "gvfs";
    return fs::path("/run/user") / std::to_string(::getuid()) / "gvfs";
}

} // namespace

GvfsCatalog::GvfsCatalog() : GvfsCatalog(user_mounts(), "/sys/bus/usb/devices") {}

GvfsCatalog::GvfsCatalog(fs::path mounts, fs::path usb_devices)
    : mounts_(std::move(mounts)), usb_devices_(std::move(usb_devices))
{
}

std::vector<DeviceInfo> GvfsCatalog::connected()
{
    struct Found {
        DeviceInfo info;
        DeviceMount mount;
    };
    std::vector<Found> found;

    std::error_code error;
    fs::directory_iterator it(mounts_, error);
    for (; !error && it != fs::directory_iterator(); it.increment(error)) {
        const auto name = it->path().filename().string();
        if (const auto mount = parse_mount(name))
            found.push_back({{name, name_of(*mount, usb_devices_)}, *mount});
    }

    std::vector<DeviceInfo> devices;
    for (const auto& one : found) {
        const auto by_afc = [&](const Found& other) {
            return other.mount.kind == MountKind::afc
                   && ends_with_serial(one.mount.host, without_dashes(other.mount.host));
        };
        if (one.mount.kind == MountKind::gphoto2 && std::ranges::any_of(found, by_afc))
            continue;
        auto info = one.info;
        // Deux appareils du même modèle : la fin de leur nom de montage, celle
        // de leur numéro de série, les distingue.
        const auto same_name = std::ranges::count_if(found, [&](const auto& other) {
            return other.mount.kind == one.mount.kind && other.info.name == one.info.name;
        });
        if (same_name > 1) {
            const auto& host = one.mount.host;
            info.name += " (…" + host.substr(host.size() - std::min<std::size_t>(4, host.size())) + ")";
        }
        devices.push_back(std::move(info));
    }
    std::ranges::sort(devices, [](const DeviceInfo& a, const DeviceInfo& b) {
        return std::tie(a.name, a.id) < std::tie(b.name, b.id);
    });
    return devices;
}

std::unique_ptr<Source> GvfsCatalog::open(const DeviceInfo& device)
{
    const auto mount = parse_mount(device.id);
    return std::make_unique<GvfsSource>(mount ? mounts_ / device.id : fs::path(), device.name,
                                        mount && may_convert(*mount));
}

} // namespace transfertphoto
