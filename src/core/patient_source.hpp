#pragma once

#include "core/source.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>

namespace transfertphoto {

// Les délais de l'attente, raccourcis par les essais.
struct PatienceTiming {
    // Entre deux regards, tant que l'appareil manque.
    std::chrono::milliseconds poll{1000};
    // Le temps laissé à un montage pour disparaître après une lecture ratée :
    // au débranchement, les lectures échouent un peu avant.
    std::chrono::milliseconds settle{1500};
};

// Une source qu'on attend. Un téléphone absent ou débranché ne fait rien
// échouer : la lecture en cours se bloque jusqu'à son retour, puis reprend là
// où elle en était, et l'analyse ou le transfert ne s'aperçoit de rien.
// L'arrêt demandé par le stop_token met fin à l'attente : la source se dit
// alors absente, comme sans moi.
//
// Un fichier a pu changer pendant l'absence, ou la carte de l'appareil :
// return_count() le signale, et ce qui copie, compare ou supprime reprend son
// fichier au début.
//
// Bloque le fil qui lit : jamais dans celui de la fenêtre. Un objet par fil et
// par travail ; la source d'origine doit lui survivre.
class PatientSource final : public Source {
public:
    // on_waiting reçoit vrai quand l'attente commence, faux quand l'appareil
    // est revenu ; rien quand l'attente est abandonnée. Appelé depuis le fil
    // qui lit.
    PatientSource(Source& source, std::stop_token stop, std::function<void(bool waiting)> on_waiting = {},
                  PatienceTiming timing = {});

    [[nodiscard]] std::string display_name() const override { return source_.display_name(); }

    // Attend elle aussi : faux seulement si l'attente a été abandonnée.
    [[nodiscard]] bool is_available() const override;

    // Interrompu par une absence, le parcours recommence au retour ; un
    // fichier déjà donné ne l'est pas une seconde fois. Les erreurs sont
    // celles du dernier parcours.
    ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop) override;

    std::size_t read_range(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override;

    // Attend comme read_range(), et rouvre le fichier au retour.
    [[nodiscard]] std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override;

    [[nodiscard]] bool is_device() const override { return source_.is_device(); }

    [[nodiscard]] std::optional<std::filesystem::path> local_path(std::string_view relative_path) const override
    {
        return source_.local_path(relative_path);
    }

    [[nodiscard]] bool has_trash() const override { return source_.has_trash(); }

    [[nodiscard]] bool may_convert_photos() const override { return source_.may_convert_photos(); }

    // Attend le retour de l'appareil, mais ne recommence pas d'elle-même :
    // rend std::errc::no_such_device, et return_count() a augmenté. À
    // l'appelant de revérifier le fichier avant de réessayer.
    [[nodiscard]] std::error_code remove_permanently(std::string_view relative_path) override;

    // Les absences que j'ai attendues, et celles que la source a vues seule :
    // un autre fil a pu la perdre et la retrouver sans que je lise rien.
    [[nodiscard]] std::uint64_t return_count() const override { return returns_ + source_.return_count(); }

private:
    class PatientFile;

    // Vrai si cette erreur est celle d'un appareil qui s'en va.
    [[nodiscard]] bool is_loss(const std::error_code& error);
    [[nodiscard]] bool vanishes_soon();
    // Faux si l'attente a été abandonnée.
    [[nodiscard]] bool wait_for_return() const;
    // Dort au plus ce temps ; faux si l'arrêt a été demandé.
    [[nodiscard]] bool sleep(std::chrono::milliseconds duration) const;

    Source& source_;
    std::stop_token stop_;
    std::function<void(bool)> on_waiting_;
    PatienceTiming timing_;
    // is_available() est const et attend pourtant : le compte la suit.
    mutable std::uint64_t returns_ = 0;
    // La dernière lecture a réussi. Après une erreur bien réelle, les
    // suivantes ne font plus patienter : un appareil qui refuse toutes les
    // lectures ne coûte ce délai qu'une fois.
    bool calm_ = true;
};

} // namespace transfertphoto
