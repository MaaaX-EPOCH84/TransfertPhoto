#pragma once

#include <wx/bitmap.h>
#include <wx/scrolwin.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

class wxKeyEvent;
class wxMouseEvent;

namespace transfertphoto::app {

// Une case de la grille : sa vignette, quand elle est prête, son nom, sa date,
// et ce qu'elle a d'anormal.
struct GridItem {
    wxString name;
    wxString date;
    wxString origin;  // d'où vient la date
    wxString kind;    // « JPEG », « HEIC »… pour l'aperçu neutre
    std::vector<std::uint8_t> jpeg; // vide tant que la vignette n'est pas prête

    bool suspicious_content = false; // la signature contredit l'extension, ou ne se lit pas
    bool doubtful_date = false;      // date invraisemblable
    bool duplicate = false;          // a au moins une copie identique
    wxString remarks;                // en infobulle, une ligne par anomalie
};

// La série d'une case : son numéro, à partir de 1, et combien elle compte de
// prises de vue. Numéro 0 : hors de toute série.
struct SeriesMark {
    std::size_t number = 0;
    std::size_t shots = 0;
};

// La grille des vignettes, dessinée à la demande : seules les cases visibles
// se dessinent, et seules leurs vignettes se décodent, gardées dans un cache
// de taille bornée. Des milliers de photos ne la ralentissent pas.
//
// La sélection dit ce qui sera transféré. Un clic n'en garde qu'une, Ctrl (ou
// Cmd) ajoute ou retire, Maj étend depuis la dernière cliquée ; la case à
// cocher d'une vignette la coche ou la décoche seule. Au clavier, les flèches
// déplacent sans rien changer, Espace coche ou décoche, Maj étend, Ctrl+A
// prend tout. Double-clic ou Entrée : voir en grand.
class ThumbnailGrid final : public wxScrolledWindow {
public:
    explicit ThumbnailGrid(wxWindow* parent);

    // Toutes sélectionnées au départ.
    void set_items(std::vector<GridItem> items);
    void set_thumbnail(std::size_t index, std::vector<std::uint8_t> jpeg);
    [[nodiscard]] std::size_t size() const { return items_.size(); }
    [[nodiscard]] const GridItem& item(std::size_t index) const { return items_.at(index); }

    [[nodiscard]] const std::vector<bool>& selection() const { return selected_; }
    [[nodiscard]] std::size_t selected_count() const;
    void select_all(bool selected);
    void set_selected(std::size_t index, bool selected);

    // Les séries, une marque par case ; un cadre et le numéro les montrent.
    void set_series(std::vector<SeriesMark> marks);

    // La case du clavier, et l'y amener en la rendant visible.
    [[nodiscard]] std::size_t focused() const { return focus_; }
    void show_item(std::size_t index);

    // Appelés au fil de la fenêtre.
    std::function<void()> on_selection_changed;
    std::function<void(std::size_t index)> on_open;

private:
    void on_paint(wxPaintEvent& event);
    void on_size(wxSizeEvent& event);
    void on_left_down(wxMouseEvent& event);
    void on_double_click(wxMouseEvent& event);
    void on_motion(wxMouseEvent& event);
    void update_hover(const wxPoint& window_point);
    void update_hover_after_scroll();
    void on_key(wxKeyEvent& event);
    void update_virtual_size();
    [[nodiscard]] int columns() const;
    const wxBitmap* bitmap(std::size_t index, bool dimmed);
    [[nodiscard]] wxRect cell(std::size_t index) const;
    [[nodiscard]] wxRect check_box(std::size_t index) const;
    [[nodiscard]] std::optional<std::size_t> hit(const wxPoint& window_point) const;
    void refresh_cell(std::size_t index);
    void make_visible(std::size_t index);
    void set_focus_item(std::size_t index);
    void select_range(std::size_t from, std::size_t to, bool keep_others);
    void changed();

    std::vector<GridItem> items_;
    std::vector<bool> selected_;
    std::vector<SeriesMark> series_;
    std::size_t focus_ = 0;  // la case du clavier
    std::size_t anchor_ = 0; // d'où part une sélection étendue par Maj
    std::optional<std::size_t> hovered_;
    // La sélection d'avant un simple clic, que le double-clic qui le suit
    // rétablit : regarder une photo en grand ne doit pas désélectionner les
    // autres.
    std::optional<std::pair<std::size_t, std::vector<bool>>> before_click_;

    // Vignettes décodées, les plus récemment dessinées en tête ; la version
    // estompée, pour une photo désélectionnée, se fait à la demande.
    struct Decoded {
        wxBitmap normal;
        wxBitmap dimmed;
        std::list<std::size_t>::iterator recent;
    };
    std::list<std::size_t> recent_;
    std::unordered_map<std::size_t, Decoded> decoded_;
};

} // namespace transfertphoto::app
