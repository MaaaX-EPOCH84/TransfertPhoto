#pragma once

#include "core/device.hpp"

#include <memory>
#include <vector>

namespace transfertphoto {

class IccHub;

// Les iPhone, téléphones Android en transfert de photos et appareils photo que
// macOS connaît par ImageCaptureCore, le service de Transfert d'images. Une
// clé ou une carte, qu'il montre aussi, se choisit comme un dossier.
//
// À créer dans le fil principal, dont la boucle d'événements reçoit les
// annonces du système : la liste est donc vide au tout début. Rien n'est
// demandé à un appareil avant open().
class IccCatalog final : public DeviceCatalog {
public:
    IccCatalog();
    ~IccCatalog() override;

    [[nodiscard]] std::vector<DeviceInfo> connected() override;
    [[nodiscard]] std::unique_ptr<Source> open(const DeviceInfo& device) override;

private:
    std::shared_ptr<IccHub> hub_;
};

} // namespace transfertphoto
