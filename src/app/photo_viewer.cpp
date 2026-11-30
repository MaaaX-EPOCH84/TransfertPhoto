#include "photo_viewer.hpp"

#include "text.hpp"
#include "thumbnails.hpp"

#include "core/media_format.hpp"
#include "core/preview.hpp"

#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace transfertphoto::app {
namespace {

// La photo entière, tournée selon son orientation et réduite pour tenir dans
// max_side. Une image vide si elle ne se lit pas.
wxImage load_photo(Source& source, const std::string& path, std::uint64_t size, int max_side)
{
    std::vector<std::uint8_t> whole(static_cast<std::size_t>(size));
    std::error_code error;
    const auto read = source.read_range(path, 0, std::as_writable_bytes(std::span(whole)), error);
    if (error || read != whole.size())
        return {};

    wxMemoryInputStream stream(whole.data(), whole.size());
    wxImage image;
    // Le décodeur réduit d'emblée par 2, 4 ou 8 tant que l'écran reste couvert.
    image.SetOption(wxIMAGE_OPTION_MAX_WIDTH, max_side);
    image.SetOption(wxIMAGE_OPTION_MAX_HEIGHT, max_side);
    // L'échec se dit dans la fenêtre, pas par une boîte d'erreur.
    const wxLogNull quiet;
    if (!image.LoadFile(stream, wxBITMAP_TYPE_JPEG))
        return {};

    // L'orientation se lit avec la vignette intégrée, par Exiv2.
    const auto preview = read_embedded_preview(source, path, size);
    image = oriented(image, preview.orientation);

    const int width = image.GetWidth();
    const int height = image.GetHeight();
    if (std::max(width, height) > max_side) {
        const double scale = static_cast<double>(max_side) / std::max(width, height);
        image.Rescale(std::max(1, static_cast<int>(width * scale)), std::max(1, static_cast<int>(height * scale)),
                      wxIMAGE_QUALITY_HIGH);
    }
    return image;
}

} // namespace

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

    if (item.format != MediaFormat::jpeg) {
        message_ = fr("Pas encore d'aperçu en grand pour ce format.");
        return;
    }
    message_ = fr("Chargement…");
    worker_ = std::jthread([this, &source, path = item.entry.relative_path, size = item.entry.size,
                            max_side](std::stop_token stop) {
        // Le compteur de références d'une wxImage n'est pas fait pour deux
        // fils : seuls ses pixels passent, et l'image se refait de l'autre côté.
        auto pixels = std::make_shared<Pixels>();
        if (const auto image = load_photo(source, path, size, max_side); image.IsOk()) {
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
        message_ = fr("Cette photo n'a pas pu être lue.");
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
