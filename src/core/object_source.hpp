#pragma once

#include "core/source.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace transfertphoto {

// Un appareil qui ne se présente pas comme un système de fichiers : il donne
// des objets, qu'un identifiant désigne et qui en contiennent d'autres. C'est
// le cas de WPD, sous Windows, et d'ImageCaptureCore, sous macOS. Tout ce qui
// ne dépend pas du système est ici, et s'éprouve donc partout.

// Un fichier, un dossier ou une mémoire de l'appareil.
struct DeviceObject {
    // Ne vaut que le temps d'une connexion : après un débranchement, le même
    // identifiant peut désigner un autre fichier.
    std::string id;
    std::string name; // en UTF-8
    bool folder = false;
    bool hidden = false;
    std::optional<std::uint64_t> size; // rien si l'appareil ne la dit pas
    std::chrono::system_clock::time_point modified{};
};

// Une connexion ouverte. Sert à plusieurs fils à la fois ; après le
// débranchement, tout y échoue, et pour toujours.
class DeviceSession {
public:
    DeviceSession() = default;
    DeviceSession(const DeviceSession&) = delete;
    DeviceSession& operator=(const DeviceSession&) = delete;
    virtual ~DeviceSession() = default;

    // Ce que contient un objet, donné au fur et à mesure ; les mémoires de
    // l'appareil si l'identifiant est vide. on_object rend faux pour en rester
    // là. Un objet illisible laisse une erreur sans arrêter les autres.
    virtual void children(std::string_view id, const std::function<bool(DeviceObject)>& on_object,
                          std::error_code& error) = 0;

    [[nodiscard]] virtual std::optional<DeviceObject> describe(std::string_view id, std::error_code& error) = 0;

    // Jamais nul : l'objet ne s'ouvre qu'à la première lecture. La connexion
    // n'a pas à lui survivre.
    [[nodiscard]] virtual std::unique_ptr<SourceFile> open(std::string_view id) = 0;

    // std::errc::operation_not_supported si l'appareil ne le permet pas.
    [[nodiscard]] virtual std::error_code remove(std::string_view id) = 0;
};

// De quoi joindre un appareil donné, branché ou non.
class DeviceConnector {
public:
    DeviceConnector() = default;
    DeviceConnector(const DeviceConnector&) = delete;
    DeviceConnector& operator=(const DeviceConnector&) = delete;
    virtual ~DeviceConnector() = default;

    // D'après la liste du système, sans rien demander à l'appareil.
    [[nodiscard]] virtual bool is_present() const = 0;

    // Nul si l'appareil n'est pas là, refuse, ou n'est pas encore prêt.
    [[nodiscard]] virtual std::shared_ptr<DeviceSession> connect() = 0;

    // Voir Source::is_preparing().
    [[nodiscard]] virtual bool is_preparing() const { return false; }

    // Voir Source::may_convert_photos().
    [[nodiscard]] virtual bool may_convert_photos() const { return false; }
};

// Le nom du dossier où les appareils rangent leurs photos, sans égard à la
// casse.
[[nodiscard]] bool is_dcim(std::string_view name);

// La source d'un tel appareil. Ses chemins commencent par le nom de la
// mémoire : « Internal storage/DCIM/Camera/IMG_0001.jpg ». Comme par GVFS, elle
// ne donne que les dossiers DCIM, ou tout l'appareil quand il n'y en a aucun,
// et un appareil verrouillé, qui ne montre rien, est un appareil absent.
//
// Un nom que Windows refuserait, ou porté deux fois dans un dossier, est
// retouché ici : il sert aussi de nom à la copie.
//
// Un fichier ouvert reste attaché à sa connexion. Celle-ci perdue, il rend
// std::errc::no_such_device pour de bon, et return_count() augmente dès que la
// suivante s'ouvre : rien ne mêle le fichier d'avant à celui d'après.
class ObjectSource final : public Source {
public:
    ObjectSource(std::unique_ptr<DeviceConnector> connector, std::string name);
    ~ObjectSource() override;

    [[nodiscard]] std::string display_name() const override { return name_; }
    [[nodiscard]] bool is_available() const override;
    [[nodiscard]] bool is_device() const override { return true; }
    [[nodiscard]] bool is_preparing() const override { return connector_->is_preparing(); }
    [[nodiscard]] bool may_convert_photos() const override { return connector_->may_convert_photos(); }
    ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop) override;
    std::size_t read_range(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override;
    [[nodiscard]] std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override;
    [[nodiscard]] std::error_code remove_permanently(std::string_view relative_path) override;
    [[nodiscard]] std::uint64_t return_count() const override;

private:
    struct Connection;
    class ObjectFile;
    using ConnectionPtr = std::shared_ptr<Connection>;
    using OnChild = std::function<bool(const std::string& path, const DeviceObject& object)>;

    struct Reached {
        ConnectionPtr connection; // nulle si l'appareil est absent
        bool opened_now = false;
        bool came_back = false; // ouverte maintenant, et pas la première
    };

    // La connexion en cours, ou une nouvelle.
    [[nodiscard]] Reached reach() const;
    [[nodiscard]] bool is_current(const ConnectionPtr& connection) const;
    void drop(const ConnectionPtr& connection) const;
    // L'appareil est là, et montre quelque chose.
    [[nodiscard]] bool responds(const Connection& connection) const;
    // Après un échec : l'erreur elle-même, ou no_such_device si c'est
    // l'appareil qui s'en va.
    [[nodiscard]] std::error_code explain(const ConnectionPtr& connection, std::error_code error) const;

    // Donne le contenu d'un dossier déjà connu, et en retient les chemins.
    static void list(Connection& connection, const std::string& folder, const OnChild& on_child,
                     std::error_code& error);
    static std::optional<DeviceObject> resolve(Connection& connection, const std::string& path,
                                               std::error_code& error);

    std::unique_ptr<DeviceConnector> connector_;
    std::string name_;
    // is_available() est const, et ouvre pourtant une connexion.
    mutable std::mutex mutex_;
    mutable ConnectionPtr connection_;
    mutable std::uint64_t connections_ = 0;
};

} // namespace transfertphoto
