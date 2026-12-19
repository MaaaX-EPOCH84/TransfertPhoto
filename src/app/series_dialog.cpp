#include "series_dialog.hpp"

#include "text.hpp"
#include "thumbnail_grid.hpp"
#include "thumbnails.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/wrapsizer.h>

#include <algorithm>
#include <utility>

namespace transfertphoto::app {
namespace {

constexpr int column_width = thumbnail_side + 40;

// Une prise de vue de la série : sa vignette, estompée quand elle ne sera pas
// transférée. Double-clic : en grand.
class ShotTile final : public wxPanel {
public:
    ShotTile(wxWindow* parent, const std::vector<std::uint8_t>& jpeg, wxString kind, std::function<void()> open)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(thumbnail_side, thumbnail_side)),
          kind_(std::move(kind)),
          open_(std::move(open))
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        if (!jpeg.empty()) {
            const wxLogNull quiet;
            wxMemoryInputStream stream(jpeg.data(), jpeg.size());
            wxImage image;
            if (image.LoadFile(stream, wxBITMAP_TYPE_JPEG)) {
                normal_ = wxBitmap(image);
                dimmed_ = wxBitmap(image.ConvertToDisabled());
            }
        }
        SetToolTip(fr("Double-clic : voir en grand"));
        Bind(wxEVT_PAINT, &ShotTile::on_paint, this);
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { open_(); });
    }

    void set_kept(bool kept)
    {
        kept_ = kept;
        Refresh();
    }

private:
    void on_paint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        const auto size = GetClientSize();
        if (normal_.IsOk()) {
            const auto& bitmap = kept_ ? normal_ : dimmed_;
            dc.DrawBitmap(bitmap, (size.x - bitmap.GetWidth()) / 2, (size.y - bitmap.GetHeight()) / 2);
            return;
        }
        // Aperçu neutre : un cadre et le format, comme dans la grille.
        const auto faint = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        dc.SetPen(wxPen(faint));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(wxRect(size).Deflate(12), 6);
        dc.SetTextForeground(faint);
        dc.SetFont(GetFont());
        const auto text = dc.GetTextExtent(kind_);
        dc.DrawText(kind_, (size.x - text.x) / 2, (size.y - text.y) / 2);
    }

    wxBitmap normal_;
    wxBitmap dimmed_;
    wxString kind_;
    bool kept_ = true;
    std::function<void()> open_;
};

class SeriesDialog final : public wxDialog {
public:
    SeriesDialog(wxWindow* parent, std::vector<PhotoSeries> series, std::size_t first, ThumbnailGrid& grid,
                 const std::function<void(wxWindow*, std::size_t)>& open)
        : wxDialog(parent, wxID_ANY, fr("Séries"), wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          series_(std::move(series)),
          current_(std::min(first, series_.size() - 1)),
          grid_(grid),
          open_(open)
    {
        auto* layout = new wxBoxSizer(wxVERTICAL);
        header_ = new wxStaticText(this, wxID_ANY, {});
        header_->SetFont(header_->GetFont().Bold());
        layout->Add(header_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
        auto* hint = new wxStaticText(this, wxID_ANY,
                                      fr("Décochez une photo pour la laisser sur la source ; double-clic pour la voir "
                                         "en grand. Rien n'est choisi d'office : toutes sont gardées."));
        hint->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        layout->Add(hint, 0, wxEXPAND | wxALL, 12);

        shots_ = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_THEME);
        shots_->SetScrollRate(0, 20);
        layout->Add(shots_, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);

        auto* footer = new wxBoxSizer(wxHORIZONTAL);
        previous_ = new wxButton(this, wxID_BACKWARD, fr("< &Précédente"));
        next_ = new wxButton(this, wxID_FORWARD, fr("&Suivante >"));
        auto* close = new wxButton(this, wxID_CLOSE, fr("&Fermer"));
        footer->Add(previous_, 0, wxRIGHT, 8);
        footer->Add(next_, 0);
        footer->AddStretchSpacer();
        footer->Add(close, 0);
        layout->Add(footer, 0, wxEXPAND | wxALL, 12);
        SetSizer(layout);

        previous_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show(current_ - 1); });
        next_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show(current_ + 1); });
        close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CLOSE); });
        SetEscapeId(wxID_CLOSE);
        SetAffirmativeId(wxID_CLOSE);

        // Cinq colonnes si l'écran le permet.
        const auto screen = wxDisplay(parent).GetClientArea();
        SetSize(std::min(FromDIP(5 * (column_width + 8) + 60), screen.width * 9 / 10),
                std::min(FromDIP(640), screen.height * 9 / 10));
        CentreOnParent();
        show(current_);
        close->SetFocus();
    }

    [[nodiscard]] std::size_t current() const { return current_; }

private:
    struct Shown {
        SeriesShot shot;
        wxCheckBox* keep = nullptr;
        ShotTile* tile = nullptr;
    };

    void show(std::size_t index)
    {
        if (index >= series_.size())
            return;
        current_ = index;
        const auto& series = series_[index];

        wxString header;
        header << fr("Série ") << index + 1 << fr(" sur ") << series_.size() << fr(" — ") << series.shots.size()
               << fr(" prises de vue");
        header_->SetLabel(header);
        previous_->Enable(index > 0);
        next_->Enable(index + 1 < series_.size());

        shown_.clear();
        shots_->DestroyChildren();
        auto* wrap = new wxWrapSizer(wxHORIZONTAL);
        for (const auto& shot : series.shots) {
            const auto& item = grid_.item(shot.photo);
            auto* column = new wxBoxSizer(wxVERTICAL);
            auto* tile = new ShotTile(shots_, item.jpeg, item.kind,
                                      [this, photo = shot.photo] { open_(this, photo); });
            column->Add(tile, 0, wxALIGN_CENTER_HORIZONTAL | wxBOTTOM, 4);

            // Une paire RAW + JPEG se montre par sa photo, et se nomme avec son RAW.
            auto name_text = item.name;
            if (shot.raw)
                name_text << fr(" + ") << grid_.item(*shot.raw).kind;
            auto* name = new wxStaticText(shots_, wxID_ANY, name_text, wxDefaultPosition,
                                          wxSize(column_width - 10, -1),
                                          wxALIGN_CENTER_HORIZONTAL | wxST_ELLIPSIZE_MIDDLE);
            name->SetToolTip(name_text);
            column->Add(name, 0, wxALIGN_CENTER_HORIZONTAL);
            auto* date = new wxStaticText(shots_, wxID_ANY, item.date, wxDefaultPosition,
                                          wxSize(column_width - 10, -1), wxALIGN_CENTER_HORIZONTAL | wxST_ELLIPSIZE_END);
            date->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
            column->Add(date, 0, wxALIGN_CENTER_HORIZONTAL | wxBOTTOM, 4);

            auto* keep = new wxCheckBox(shots_, wxID_ANY, fr("Garder"), wxDefaultPosition, wxDefaultSize,
                                        wxCHK_3STATE);
            column->Add(keep, 0, wxALIGN_CENTER_HORIZONTAL);
            wrap->Add(column, 0, wxALL, 8);

            const auto position = shown_.size();
            shown_.push_back({shot, keep, tile});
            keep->Bind(wxEVT_CHECKBOX, [this, position](wxCommandEvent&) { keep_changed(position); });
            refresh_shot(shown_.back());
        }
        shots_->SetSizer(wrap);
        shots_->FitInside();
        shots_->Scroll(0, 0);
        Layout();
    }

    // La case dit la sélection de la grille ; pour une paire dont un seul
    // fichier est sélectionné, elle reste indéterminée.
    void refresh_shot(Shown& shown)
    {
        const auto& selection = grid_.selection();
        const bool photo = selection[shown.shot.photo];
        const bool raw = shown.shot.raw ? bool{selection[*shown.shot.raw]} : photo;
        shown.keep->Set3StateValue(photo && raw ? wxCHK_CHECKED : (photo || raw ? wxCHK_UNDETERMINED : wxCHK_UNCHECKED));
        shown.tile->set_kept(photo || raw);
    }

    void keep_changed(std::size_t position)
    {
        auto& shown = shown_.at(position);
        const bool keep = shown.keep->Get3StateValue() != wxCHK_UNCHECKED;
        grid_.set_selected(shown.shot.photo, keep);
        if (shown.shot.raw)
            grid_.set_selected(*shown.shot.raw, keep);
        refresh_shot(shown);
    }

    std::vector<PhotoSeries> series_;
    std::size_t current_;
    ThumbnailGrid& grid_;
    std::function<void(wxWindow*, std::size_t)> open_;
    wxStaticText* header_ = nullptr;
    wxScrolledWindow* shots_ = nullptr;
    wxButton* previous_ = nullptr;
    wxButton* next_ = nullptr;
    std::vector<Shown> shown_;
};

} // namespace

std::size_t show_series(wxWindow* parent, std::vector<PhotoSeries> series, std::size_t first, ThumbnailGrid& grid,
                        const std::function<void(wxWindow* parent, std::size_t index)>& open)
{
    if (series.empty())
        return 0;
    SeriesDialog dialog(parent, std::move(series), first, grid, open);
    dialog.ShowModal();
    return dialog.current();
}

} // namespace transfertphoto::app
