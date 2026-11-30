#pragma once

#include "core/inventory.hpp"
#include "core/local_date_time.hpp"
#include "core/transfer.hpp"
#include "core/transfer_plan.hpp"

#include <filesystem>
#include <string>
#include <system_error>

namespace transfertphoto {

// Le dossier des journaux du système, pour ne pas mêler de fichiers texte à
// la bibliothèque de photos :
//   Windows : %LOCALAPPDATA%\TransfertPhoto\Journaux
//   macOS : ~/Library/Logs/TransfertPhoto
//   Linux : $XDG_STATE_HOME/transfertphoto, à défaut ~/.local/state/transfertphoto
[[nodiscard]] std::filesystem::path journal_directory();

struct JournalHeader {
    LocalDateTime started;
    std::string source;                   // le nom que montre la fenêtre
    std::filesystem::path destination;
    TransferOptions options;
};

// Le texte du journal, en UTF-8 : en tête la date, la source, la destination,
// le mode et les options ; puis une ligne par fichier — origine, destination,
// résultat — pour le ménage des doublons, le transfert, et ce qui n'a pas été
// transféré ; enfin un bilan.
[[nodiscard]] std::string journal_text(const JournalHeader& header, const TransferPlan& plan,
                                       const TransferReport& report, const Inventory& source_inventory,
                                       const Inventory& destination_inventory);

// Écrit le journal dans directory, sous « AAAA-MM-JJ HH-MM-SS.txt » de son
// début, et rend son chemin ; jamais par-dessus un autre journal.
[[nodiscard]] std::filesystem::path write_journal(const std::filesystem::path& directory, const JournalHeader& header,
                                                  const std::string& text, std::error_code& error);

} // namespace transfertphoto
