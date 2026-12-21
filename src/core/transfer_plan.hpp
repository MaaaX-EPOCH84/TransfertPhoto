#pragma once

#include "core/dating.hpp"
#include "core/duplicate_decisions.hpp"
#include "core/duplicates.hpp"
#include "core/implausible_date.hpp"
#include "core/inventory.hpp"
#include "core/local_date_time.hpp"
#include "core/series.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace transfertphoto {

struct TransferOptions {
    TransferMode mode = TransferMode::copy;
    bool sort_by_date = true;    // la case « classer par date », cochée par défaut
    bool verify_copies = false;  // relire chaque copie ; toujours fait en déplacement
    // En déplacement, les photos écartées des séries vont à la corbeille au
    // lieu de rester sur la source. Choisi au récapitulatif, pour ce
    // transfert seulement : jamais mémorisé.
    bool trash_set_aside = false;
};

// Les choix faits devant les dates invraisemblables, au rang de
// Inventory::media de la source, et « appliquer à tous » pour ce transfert.
struct DateAnswers {
    std::vector<std::optional<ImplausibleDateChoice>> media; // peut être plus court
    std::optional<ImplausibleDateChoice> all;
};

// Une photo ou une vidéo à copier ou à déplacer, avec ses accompagnants.
struct FileOperation {
    std::size_t media_index = 0; // dans l'inventaire de la source
    std::string folder;          // relatif à la destination, « / » ; vide pour la racine
    std::string name;
    std::vector<std::string> companion_names; // au rang de MediaItem::companions
    LocalDateTime date;          // la date qui a décidé du dossier
    DateOrigin origin = DateOrigin::modification;
    std::uint64_t bytes = 0;     // la photo et ses accompagnants
};

// Une série dont des photos sont écartées : désélectionnées, elles restent
// sur la source, ou vont à la corbeille en déplacement si on l'a choisi.
struct SeriesTrim {
    std::size_t number = 0;             // de la série, compté depuis 1, comme dans la grille
    std::vector<std::size_t> kept;      // rangs dans la source : sélectionnées et transférées
    std::vector<std::size_t> set_aside; // rangs dans la source : désélectionnées
    std::size_t companions = 0;         // accompagnants des écartées
};

// Ce que le récapitulatif montre avant de lancer : rien n'a encore été écrit.
struct TransferPlan {
    // Questions encore ouvertes : tant qu'il y en a, rien d'autre n'est rempli.
    std::vector<std::size_t> pending_dates; // rangs dans la source
    std::vector<PendingQuestion> pending_duplicates;

    std::vector<FileOperation> operations; // dans l'ordre des chemins de la source
    DuplicatePlan duplicates;              // le ménage, fait avant le transfert
    std::vector<std::size_t> skipped_for_date; // « ne pas transférer » devant une date
    std::vector<std::size_t> not_selected;     // laissées sur la source par la sélection
    // Les séries qui ont des photos écartées ; celles-ci sont aussi dans
    // not_selected.
    std::vector<SeriesTrim> series;

    std::uint64_t bytes_to_write = 0;
    std::optional<std::uint64_t> free_space; // de la destination, si on la connaît
    std::size_t companions = 0;              // accompagnants transférés

    // Rien à demander, et assez de place (ou une place inconnue).
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] bool enough_space() const noexcept;
    // Les photos écartées des séries, toutes séries confondues.
    [[nodiscard]] std::size_t set_aside_count() const noexcept;
};

// Ce que le transfert supprimera de chaque côté, accompagnants compris : en
// déplacement, chaque photo transférée et ses accompagnants ; et le ménage
// des doublons ; en déplacement avec trash_set_aside, les photos écartées des
// séries qui ont une photo gardée, et leurs accompagnants. La fenêtre en tire
// la double confirmation d'un volume sans corbeille.
struct PlannedDeletions {
    std::size_t source = 0;
    std::size_t destination = 0;
};
[[nodiscard]] PlannedDeletions planned_deletions(const TransferPlan& plan, const TransferOptions& options);

// Rassemble tout ce qu'il faut pour lancer, sans rien écrire. destination_date
// sert à présélectionner la copie gardée parmi les doublons de la destination.
// selected, au rang de la source, dit ce qui est transféré (vide : tout) ; une
// photo désélectionnée reste sur la source avec ses accompagnants, et sa date
// ne se demande pas. Les doublons donnés doivent déjà ne porter que sur la
// sélection (restrict_to_selection).
//
// series, rendues par find_series() sur les candidats au rang de la source,
// donnent les photos écartées : celles d'une série qui sont désélectionnées.
// Une photo gardée est une photo de la série sélectionnée et transférée par
// ce plan ; sélectionnée mais non transférée (doublon, date), elle n'est ni
// l'une ni l'autre.
[[nodiscard]] TransferPlan plan_transfer(const Inventory& source, const Dating& source_dating,
                                         const std::vector<DateVerdict>& verdicts, const DateAnswers& date_answers,
                                         const Inventory& destination, const DuplicateSearch& duplicates,
                                         const DuplicateAnswers& duplicate_answers, const TransferOptions& options,
                                         const DestinationDate& destination_date,
                                         std::optional<std::uint64_t> free_space,
                                         const std::vector<bool>& selected = {},
                                         std::span<const PhotoSeries> series = {});

// L'espace libre du volume où se trouve path, ou de son plus proche parent qui
// existe (la destination n'existe pas toujours encore).
[[nodiscard]] std::optional<std::uint64_t> free_space_at(const std::filesystem::path& path);

} // namespace transfertphoto
