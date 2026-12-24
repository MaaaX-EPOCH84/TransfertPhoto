#pragma once

#include "core/device.hpp"

#include <filesystem>
#include <memory>
#include <vector>

namespace transfertphoto {

// Les téléphones et appareils photo que le bureau a déjà montés par GVFS
// (Linux). Je ne monte rien moi-même : un appareil que le bureau n'a pas monté
// n'est pas montré.
//
// Chaque montage est un dossier dont le nom dit la nature et l'appareil :
// « mtp:host=… » (Android), « gphoto2:host=… » (appareil photo, ou téléphone en
// PTP), « afc:host=… » (iPhone, iPad). Ce nom sert d'identité. GVFS le tire du
// numéro de série USB ; un appareil sans numéro de série ne se distingue pas
// d'un autre du même modèle, et un vieux montage nommé d'après le port USB
// n'est pas reconnu une fois rebranché.
//
// Un iPhone est souvent monté deux fois, par afc et par gphoto2 : seul afc est
// alors montré.
//
// La source ne donne que les dossiers DCIM, à la racine ou dans chaque
// mémoire ; tout l'appareil quand il n'y en a aucun. Elle ne donne pas de
// chemin local : ce qui passe par là lirait l'appareil comme un disque.
class GvfsCatalog final : public DeviceCatalog {
public:
    // Le dossier des montages de l'utilisateur, et les appareils USB d'après
    // le noyau, où je lis de quoi leur donner un nom.
    GvfsCatalog();
    GvfsCatalog(std::filesystem::path mounts, std::filesystem::path usb_devices);

    [[nodiscard]] std::vector<DeviceInfo> connected() override;
    [[nodiscard]] std::unique_ptr<Source> open(const DeviceInfo& device) override;

private:
    std::filesystem::path mounts_;
    std::filesystem::path usb_devices_;
};

} // namespace transfertphoto
