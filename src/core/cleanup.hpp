#pragma once

#include "core/byte_compare.hpp"
#include "core/deleter.hpp"
#include "core/duplicate_decisions.hpp"
#include "core/inventory.hpp"
#include "core/source.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <stop_token>
#include <system_error>
#include <vector>

namespace transfertphoto {

// Ce qu'est devenue une suppression prévue par le ménage des doublons.
struct CleanupEntry {
    FileRef media;                        // la photo ou la vidéo en cause
    std::optional<std::size_t> companion; // rang de l'accompagnant, s'il s'agit de lui
    enum class Outcome {
        removed,       // supprimée : voir deletion
        not_identical, // pas identique à sa référence : gardée
        unreadable,    // la comparaison n'a pas pu se faire : gardée
        carrier_kept,  // accompagnant d'une photo gardée : gardé avec elle
    };
    Outcome outcome = Outcome::removed;
    DeletionOutcome deletion = DeletionOutcome::failed; // pour removed, et pour un échec
    std::error_code error;
};

struct CleanupReport {
    std::vector<CleanupEntry> entries; // dans l'ordre du plan
    bool interrupted = false;

    // Les photos et vidéos qui ont bien disparu.
    [[nodiscard]] std::vector<FileRef> removed_media() const;
};

// Fait le ménage des doublons avant le transfert : chaque suppression du plan
// est d'abord comparée octet par octet à sa référence, et n'a lieu que si les
// deux sont identiques ; ses accompagnants jumeaux, comparés de même, partent
// avec elle. Une photo gardée garde aussi ses accompagnants. La suppression
// passe par la corbeille, ou est définitive sur un volume sans corbeille si
// la fenêtre l'a fait confirmer. L'arrêt se vérifie avant chaque comparaison ;
// ce qui est fait reste fait.
[[nodiscard]] CleanupReport clean_duplicates(Source& source, const Inventory& source_inventory, Source& destination,
                                             const Inventory& destination_inventory, const DuplicatePlan& plan,
                                             Deleter& deleter, bool permanent_deletion_confirmed,
                                             std::stop_token stop);

} // namespace transfertphoto
