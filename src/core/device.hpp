#pragma once

#include "core/source.hpp"

#include <memory>
#include <string>
#include <vector>

namespace transfertphoto {

// Un téléphone ou un appareil photo branché, tel qu'on le montre et tel qu'on
// s'en souvient d'une fois sur l'autre.
struct DeviceInfo {
    // Ce qui le distingue des autres, le même à chaque branchement, tiré de
    // son numéro de série quand le système le donne. Opaque : ne se montre
    // pas. Jamais vide.
    std::string id;
    // Le nom à montrer, en UTF-8. Il peut changer sans que l'appareil change.
    std::string name;

    friend bool operator==(const DeviceInfo&, const DeviceInfo&) = default;
};

// Un appareil branché, et son numéro de série s'il en a un.
struct ConnectedDevice {
    DeviceInfo info;
    std::string serial;
};

// La liste à montrer, dans l'ordre des noms. Un appareil vu deux fois n'y est
// qu'une ; à deux appareils du même nom s'ajoute la fin de leur numéro de
// série, ou de leur identité.
[[nodiscard]] std::vector<DeviceInfo> devices_to_show(const std::vector<ConnectedDevice>& found);

// Les appareils que voit le système.
class DeviceCatalog {
public:
    DeviceCatalog() = default;
    DeviceCatalog(const DeviceCatalog&) = delete;
    DeviceCatalog& operator=(const DeviceCatalog&) = delete;
    virtual ~DeviceCatalog() = default;

    // Ceux qui sont branchés maintenant, dans l'ordre de leur nom.
    [[nodiscard]] virtual std::vector<DeviceInfo> connected() = 0;

    // La source d'un appareil, branché ou non, jamais nulle : pour un appareil
    // absent, is_available() reste faux jusqu'à ce qu'il soit branché, puis la
    // même source sert, et sert encore après un débranchement. L'appareil se
    // reconnaît à son id seul ; le nom est celui à montrer en attendant.
    [[nodiscard]] virtual std::unique_ptr<Source> open(const DeviceInfo& device) = 0;
};

// Le catalogue de ce système, à demander dans le fil principal ; ou rien là où
// les appareils ne sont pas gérés : seuls les dossiers y servent de source.
[[nodiscard]] std::unique_ptr<DeviceCatalog> system_device_catalog();

} // namespace transfertphoto
