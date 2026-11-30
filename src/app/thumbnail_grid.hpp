#pragma once

#include <wx/bitmap.h>
#include <wx/scrolwin.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

namespace transfertphoto::app {

// Une case de la grille : sa vignette, quand elle est prête, et son nom.
struct GridItem {
    wxString name;
    wxString date;
    wxString origin;  // d'où vient la date
    wxString kind;    // « JPEG », « HEIC »… pour l'aperçu neutre
    std::vector<std::uint8_t> jpeg; // vide tant que la vignette n'est pas prête
};

// La grille des vignettes, dessinée à la demande : seules les cases visibles
// se dessinent, et seules leurs vignettes se décodent, gardées dans un cache
// de taille bornée. Des milliers de photos ne la ralentissent pas.
class ThumbnailGrid final : public wxScrolledWindow {
public:
    explicit ThumbnailGrid(wxWindow* parent);

    void set_items(std::vector<GridItem> items);
    void set_thumbnail(std::size_t index, std::vector<std::uint8_t> jpeg);
    [[nodiscard]] std::size_t size() const { return items_.size(); }

private:
    void on_paint(wxPaintEvent& event);
    void on_size(wxSizeEvent& event);
    void update_virtual_size();
    [[nodiscard]] int columns() const;
    const wxBitmap* bitmap(std::size_t index);
    [[nodiscard]] wxRect cell(std::size_t index) const;

    std::vector<GridItem> items_;
    // Vignettes décodées, les plus récemment dessinées en tête.
    std::list<std::size_t> recent_;
    std::unordered_map<std::size_t, std::pair<wxBitmap, std::list<std::size_t>::iterator>> decoded_;
};

} // namespace transfertphoto::app
