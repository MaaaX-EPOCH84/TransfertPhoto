#pragma once

#include "core/inventory.hpp"
#include "core/source.hpp"

#include <wx/bitmap.h>
#include <wx/dialog.h>
#include <wx/image.h>

#include <thread>
#include <vector>

class wxPanel;
class wxPaintEvent;

namespace transfertphoto::app {

// Une photo en grand. Elle est décodée en entier dans un fil à part (un RAW,
// par son plus grand aperçu intégré ; une vidéo, par l'image de sa
// vignette), réduite à la taille de l'écran, et la fenêtre ne se fige pas
// en attendant. Les formats qui ne se décodent pas encore ici n'ont pas
// d'aperçu (étape 7).
class PhotoViewer final : public wxDialog {
public:
    PhotoViewer(wxWindow* parent, Source& source, const MediaItem& item, const wxString& caption);
    ~PhotoViewer() override;

private:
    struct Pixels {
        int width = 0;
        int height = 0;
        std::vector<unsigned char> rgb; // vide si la photo ne s'est pas lue
    };

    void on_paint(wxPaintEvent& event);
    void show(const Pixels& pixels);

    wxPanel* canvas_ = nullptr;
    wxImage image_;   // la photo, déjà réduite à la taille de l'écran
    wxBitmap shown_;  // à la taille du cadre, refaite quand il change
    wxString message_;
    bool raw_ = false;
    bool video_ = false;
    std::jthread worker_;
};

} // namespace transfertphoto::app
