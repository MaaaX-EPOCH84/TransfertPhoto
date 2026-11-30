#pragma once

#include "core/cleanup.hpp"
#include "core/deleter.hpp"
#include "core/inventory.hpp"
#include "core/safe_copy.hpp"
#include "core/source.hpp"
#include "core/transfer_plan.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <system_error>
#include <vector>

namespace transfertphoto {

// Une copie : la photo ou la vidéo, ou l'un de ses accompagnants.
struct CopiedFile {
    std::string source_path;          // relatif à la source
    std::filesystem::path destination; // chemin final, pour une copie réussie
    CopyResult::Outcome outcome = CopyResult::Outcome::copied;
    std::error_code error;
    bool verified = false;
    // En déplacement : ce qu'est devenu l'original.
    std::optional<DeletionOutcome> source_deletion;
    std::error_code deletion_error;
};

// Le sort d'une opération du plan.
struct FileTransfer {
    std::size_t media_index = 0;
    CopiedFile media;
    std::vector<CopiedFile> companions; // au rang de MediaItem::companions

    // La photo et tous ses accompagnants sont arrivés.
    [[nodiscard]] bool succeeded() const noexcept;
};

struct TransferProgress {
    std::size_t files_done = 0; // opérations terminées
    std::size_t files_total = 0;
    std::uint64_t bytes_done = 0;  // lus de la source, et relus des copies
    std::uint64_t bytes_total = 0;
};

struct TransferReport {
    ScanOutcome outcome = ScanOutcome::completed; // interrompu, ou source perdue
    std::size_t leftovers_removed = 0;            // temporaires d'un transfert précédent
    CleanupReport cleanup;
    std::vector<FileTransfer> files; // les opérations menées, dans l'ordre du plan

    [[nodiscard]] std::vector<const FileTransfer*> failures() const;
};

struct TransferRequest {
    Source& source;
    const Inventory& source_inventory;
    Source& destination; // la destination vue comme une source, pour le ménage
    const Inventory& destination_inventory;
    std::filesystem::path destination_root;
    const TransferPlan& plan; // prêt : plan.ready()
    TransferOptions options;
    Deleter& deleter;
    bool permanent_deletion_confirmed = false; // double confirmation donnée par la fenêtre
};

// Mène le transfert : efface les temporaires d'un transfert précédent, fait
// le ménage des doublons, puis copie ou déplace chaque photo et vidéo avec ses
// accompagnants, dans l'ordre du plan.
//
//   - chaque copie est sûre (safe_copy) et, en déplacement, toujours relue ;
//   - en déplacement, une photo et ses accompagnants ne quittent la source
//     qu'ensemble, une fois tous arrivés et vérifiés ;
//   - un nom pris entre le récapitulatif et la copie passe au numéro suivant ;
//   - une erreur sur un fichier n'arrête rien : sa source reste, l'échec se
//     liste ; une source qui disparaît arrête tout, de même qu'un arrêt
//     demandé, entre deux blocs, sans fichier temporaire laissé.
[[nodiscard]] TransferReport run_transfer(const TransferRequest& request, std::stop_token stop,
                                          const std::function<void(const TransferProgress&)>& on_progress = {});

} // namespace transfertphoto
