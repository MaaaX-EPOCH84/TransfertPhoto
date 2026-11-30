#pragma once

#include "core/session.hpp"

#include <wx/string.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class wxWindow;

namespace transfertphoto::app {

// Ce qu'un dialogue montre d'un fichier : sa vignette et sa légende.
struct FileView {
    std::vector<std::uint8_t> jpeg; // vide : aperçu neutre
    wxString kind;                  // « JPEG », « MP4 »… pour l'aperçu neutre
    wxString name;
    wxString path;                  // chemin relatif, en infobulle
    wxString date;                  // date et origine
};
using FileViewer = std::function<FileView(FileRef file)>;

// Une question par dialogue, la réponse rangée dans la session. Faux si l'on
// renonce : les réponses déjà données restent, on reprendra là.
// remaining : les questions en suspens après celle-ci.
[[nodiscard]] bool ask_duplicate(wxWindow* parent, TransferSession& session, const PendingQuestion& question,
                                 const FileViewer& view, std::size_t remaining);
[[nodiscard]] bool ask_date(wxWindow* parent, TransferSession& session, std::size_t media_index, const FileView& view,
                            std::size_t remaining);

} // namespace transfertphoto::app
