#pragma once

#include "core/session.hpp"

#include <filesystem>
#include <optional>

class wxWindow;

namespace transfertphoto::app {

// Ce que rend le récapitulatif quand on lance.
struct Launch {
    // Deux fois confirmée : les fichiers d'un volume sans corbeille seront
    // supprimés pour de bon.
    bool permanent_deletion_confirmed = false;
};

// L'essai à blanc d'un plan prêt : ce qui partira, où, ce qui sera supprimé,
// ce qui restera, et la place qu'il faut. Rien si l'on ne lance pas. Une
// suppression sur un volume sans corbeille demande deux confirmations.
[[nodiscard]] std::optional<Launch> show_recap(wxWindow* parent, const TransferSession& session,
                                               const TransferPlan& plan, const std::filesystem::path& source_root,
                                               const std::filesystem::path& destination_root);

} // namespace transfertphoto::app
