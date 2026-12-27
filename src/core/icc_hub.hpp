#pragma once

// En-tête Objective-C++, pour icc_*.mm et leurs essais. Comptage de
// références à la main, comme dans trash_mac.mm.

#include "core/device.hpp"
#include "core/object_source.hpp"

#import <Foundation/Foundation.h>
#import <ImageCaptureCore/ImageCaptureCore.h>

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

@class TransfertPhotoDeviceObserver;

namespace transfertphoto {

// Les délais, raccourcis par les essais.
struct IccTiming {
    // La liste des photos est finie quand plus rien ne s'y ajoute depuis ce
    // temps. macOS l'annonce, mais un iPhone déverrouillé après coup la remplit
    // ensuite.
    std::chrono::milliseconds quiet{2000};
    // Le même, quand macOS ne dit pas l'avoir lue à 100 %.
    std::chrono::milliseconds stalled{15'000};
    // Au-delà, une lecture ou une suppression restée sans réponse a échoué.
    std::chrono::milliseconds answer{60'000};
    // Avant de redemander une ouverture refusée, et une restée sans réponse.
    std::chrono::milliseconds retry{2000};
    std::chrono::milliseconds unanswered{30'000};
};

class IccDevice;

// Les appareils que macOS annonce, et leur état.
//
// macOS fait ses annonces dans le fil principal. Aucun autre fil ne l'attend
// jamais : la fenêtre, en se fermant, bloque le fil principal jusqu'à la fin de
// l'analyse ou du transfert, qui ne doit donc pas dépendre de lui. Un appareil
// pas encore prêt se dit absent, et PatientSource repasse.
class IccHub final : public std::enable_shared_from_this<IccHub> {
public:
    explicit IccHub(IccTiming timing = {});
    ~IccHub();
    IccHub(const IccHub&) = delete;
    IccHub& operator=(const IccHub&) = delete;

    // Commence à chercher. Fil principal.
    void browse();

    // Dans n'importe quel fil.
    [[nodiscard]] std::vector<DeviceInfo> connected() const;
    [[nodiscard]] bool is_present(const std::string& id) const;
    [[nodiscard]] bool is_preparing(const std::string& id) const;
    // Nul tant que la liste des photos n'est pas lue ; la demande au besoin.
    [[nodiscard]] std::shared_ptr<DeviceSession> connect(const std::string& id);

    // Les annonces de macOS, relayées par l'observateur. Fil principal.
    void device_added(ICDevice* device);
    void device_removed(ICDevice* device);
    [[nodiscard]] std::shared_ptr<IccDevice> find(ICDevice* device) const;

private:
    [[nodiscard]] std::shared_ptr<IccDevice> find(const std::string& id) const;

    IccTiming timing_;
    TransfertPhotoDeviceObserver* observer_ = nil;
    ICDeviceBrowser* browser_ = nil;
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<IccDevice>> devices_;
};

} // namespace transfertphoto
