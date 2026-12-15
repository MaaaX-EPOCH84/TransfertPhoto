#include "photo_viewer.hpp"

#include "text.hpp"
#include "thumbnails.hpp"

#include "core/media_format.hpp"

#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace transfertphoto::app {

PhotoViewer::PhotoViewer(wxWindow* parent, Source& source, const MediaItem& item, const wxString& caption)
    : wxDialog(parent, wxID_ANY, caption, wxDefaultPosition, wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER | wxMAXIMIZE_BOX)
{
    // Les quatre cinquièmes de l'écran de la fenêtre principale.
    const auto display_index = wxDisplay::GetFromWindow(parent);
    const auto area =
        wxDisplay(display_index == wxNOT_FOUND ? 0u : static_cast<unsigned>(display_index)).GetClientArea();
    const int max_side = std::max(area.width, area.height);

    canvas_ = new wxPanel(this, wxID_ANY);
    canvas_->SetBackgroundStyle(wxBG_STYLE_PAINT);
    canvas_->Bind(wxEVT_PAINT, &PhotoViewer::on_paint, this);
    canvas_->Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
        shown_ = wxBitmap();
        canvas_->Refresh();
        event.Skip();
    });

    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(canvas_, 1, wxEXPAND);
    auto* bottom = new wxBoxSizer(wxHORIZONTAL);
    bottom->Add(new wxStaticText(this, wxID_ANY, caption), 1, wxALIGN_CENTER_VERTICAL);
    // Échap ferme, par ce bouton.
    bottom->Add(new wxButton(this, wxID_CANCEL, fr("Fermer")), 0);
    layout->Add(bottom, 0, wxEXPAND | wxALL, 8);
    SetSizer(layout);
    SetSize(area.width * 4 / 5, area.height * 4 / 5);
    CentreOnParent();

    if (!has_large_view(item.format)) {
        message_ = fr("Pas encore d'aperçu en grand pour ce format.");
        return;
    }
    raw_ = is_raw(item.format);
    video_ = kind_of(item.format) == MediaKind::video;
    message_ = fr("Chargement…");
    worker_ = std::jthread([this, &source, item, max_side](std::stop_token stop) {
        // Le compteur de références d'une wxImage n'est pas fait pour deux
        // fils : seuls ses pixels passent, et l'image se refait de l'autre côté.
        auto pixels = std::make_shared<Pixels>();
        if (const auto image = load_large_view(source, item, max_side); image.IsOk()) {
            pixels->width = image.GetWidth();
            pixels->height = image.GetHeight();
            const auto* rgb = image.GetData();
            pixels->rgb.assign(rgb, rgb + static_cast<std::size_t>(pixels->width) * pixels->height * 3);
        }
        if (!stop.stop_requested())
            CallAfter([this, pixels] { show(*pixels); });
    });
}

PhotoViewer::~PhotoViewer()
{
    // Avant que la fenêtre ne disparaisse : le fil la rappelle.
    worker_.request_stop();
    if (worker_.joinable())
        worker_.join();
}

void PhotoViewer::show(const Pixels& pixels)
{
    if (pixels.rgb.empty()) {
        // Un RAW n'est montré que par son aperçu ; il n'est pas développé.
        message_ = raw_     ? fr("Ce RAW ne porte pas d'aperçu lisible.")
                   : video_ ? fr("Aucune image de cette vidéo n'a pu être lue.")
                            : fr("Cette photo n'a pas pu être lue.");
    } else {
        image_.Create(pixels.width, pixels.height, false);
        std::copy(pixels.rgb.begin(), pixels.rgb.end(), image_.GetData());
    }
    shown_ = wxBitmap();
    canvas_->Refresh();
}

void PhotoViewer::on_paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(canvas_);
    // Un fond sombre et neutre, qui ne fausse pas les couleurs de la photo.
    dc.SetBackground(wxBrush(wxColour(32, 32, 32)));
    dc.Clear();
    const auto frame = canvas_->GetClientSize();

    if (!image_.IsOk()) {
        dc.SetFont(canvas_->GetFont());
        dc.SetTextForeground(wxColour(200, 200, 200));
        const auto size = dc.GetTextExtent(message_);
        dc.DrawText(message_, (frame.x - size.x) / 2, (frame.y - size.y) / 2);
        return;
    }

    if (!shown_.IsOk()) {
        // Jamais agrandie : une petite photo reste à sa taille.
        const double scale = std::min({1.0, static_cast<double>(frame.x) / image_.GetWidth(),
                                       static_cast<double>(frame.y) / image_.GetHeight()});
        const int width = std::max(1, static_cast<int>(image_.GetWidth() * scale));
        const int height = std::max(1, static_cast<int>(image_.GetHeight() * scale));
        shown_ = wxBitmap(scale < 1.0 ? image_.Scale(width, height, wxIMAGE_QUALITY_HIGH) : image_);
    }
    dc.DrawBitmap(shown_, (frame.x - shown_.GetWidth()) / 2, (frame.y - shown_.GetHeight()) / 2);
}

} // namespace transfertphoto::app
