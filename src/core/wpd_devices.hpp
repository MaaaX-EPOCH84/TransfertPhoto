#pragma once

#include "core/device.hpp"
#include "core/wpd_session.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

struct _GUID;

namespace transfertphoto {

// Les téléphones et appareils photo que Windows connaît par WPD, son interface
// pour les appareils sans lettre de lecteur : Android en transfert de fichiers
// ou de photos, iPhone, appareil photo.
//
// La liste vient du Plug and Play : elle ne demande rien aux appareils, et ne
// se bloque pas sur l'un d'eux. Une clé ou une carte n'y est pas, même si
// Windows la présente aussi par WPD : elle se choisit comme un dossier. Sans
// numéro de série, un appareil n'est reconnu que rebranché au même endroit.
//
// Un seul fil à la fois ; les sources, elles, servent à plusieurs.
class WpdCatalog final : public DeviceCatalog {
public:
    [[nodiscard]] std::vector<DeviceInfo> connected() override;
    [[nodiscard]] std::unique_ptr<Source> open(const DeviceInfo& device) override;

private:
    struct Known {
        std::string name; // vide si Windows n'en donne aucun
        bool mass_storage = false;
    };

    ComRuntime com_;
    // Par nom Plug and Play : Windows n'est interrogé qu'à l'arrivée d'un
    // appareil, tant qu'il a un nom à lui donner.
    std::map<std::wstring, Known> known_;
};

// Un appareil présent qui offre une certaine interface : son nom Plug and Play,
// et les identifiants d'instance attendus par wpd_identity().
struct PresentDevice {
    std::wstring interface_name;
    std::vector<std::string> instances;
};
[[nodiscard]] std::vector<PresentDevice> present_devices(const _GUID& interface_class);

} // namespace transfertphoto
