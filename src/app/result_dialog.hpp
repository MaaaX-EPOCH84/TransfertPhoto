#pragma once

#include "core/session.hpp"
#include "core/source.hpp"

#include <filesystem>

class wxWindow;

namespace transfertphoto::app {

// Le bilan d'un transfert : ce qui est arrivé, ce qui a échoué et pourquoi,
// le ménage ; de quoi ouvrir le journal et la destination.
void show_result(wxWindow* parent, const TransferSession& session, const TransferPlan& plan, const TransferRun& run,
                 const Source& source, const std::filesystem::path& destination_root);

} // namespace transfertphoto::app
