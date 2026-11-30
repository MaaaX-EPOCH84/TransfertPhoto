#include "thumbnail_grid.hpp"

#include "thumbnails.hpp"

#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <wx/settings.h>

#include <algorithm>

namespace transfertphoto::app {
namespace {

constexpr int cell_width = thumbnail_side + 24;
constexpr int cell_height = thumbnail_side + 70;
constexpr std::size_t decoded_capacity = 400;

} // namespace

ThumbnailGrid::ThumbnailGrid(wxWindow* parent)
    : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_THEME)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetScrollRate(0, 20);
    Bind(wxEVT_PAINT, &ThumbnailGrid::on_paint, this);
    Bind(wxEVT_SIZE, &ThumbnailGrid::on_size, this);
}

void ThumbnailGrid::set_items(std::vector<GridItem> items)
{
    items_ = std::move(items);
    decoded_.clear();
    recent_.clear();
    update_virtual_size();
    Scroll(0, 0);
    Refresh();
}

void ThumbnailGrid::set_thumbnail(std::size_t index, std::vector<std::uint8_t> jpeg)
{
    if (index >= items_.size())
        return;
    items_[index].jpeg = std::move(jpeg);
    const auto box = cell(index);
    RefreshRect(wxRect(CalcScrolledPosition(box.GetTopLeft()), box.GetSize()));
}

int ThumbnailGrid::columns() const
{
    return std::max(1, GetClientSize().GetWidth() / cell_width);
}

wxRect ThumbnailGrid::cell(std::size_t index) const
{
    const auto per_row = static_cast<std::size_t>(columns());
    return {static_cast<int>(index % per_row) * cell_width, static_cast<int>(index / per_row) * cell_height,
            cell_width, cell_height};
}

void ThumbnailGrid::update_virtual_size()
{
    const auto per_row = static_cast<std::size_t>(columns());
    const auto rows = (items_.size() + per_row - 1) / per_row;
    SetVirtualSize(GetClientSize().GetWidth(), static_cast<int>(rows) * cell_height);
}

void ThumbnailGrid::on_size(wxSizeEvent& event)
{
    update_virtual_size();
    Refresh();
    event.Skip();
}

const wxBitmap* ThumbnailGrid::bitmap(std::size_t index)
{
    if (const auto found = decoded_.find(index); found != decoded_.end()) {
        recent_.splice(recent_.begin(), recent_, found->second.second);
        return &found->second.first;
    }
    const auto& jpeg = items_[index].jpeg;
    if (jpeg.empty())
        return nullptr;
    wxMemoryInputStream stream(jpeg.data(), jpeg.size());
    wxImage image;
    if (!image.LoadFile(stream, wxBITMAP_TYPE_JPEG))
        return nullptr;
    if (decoded_.size() >= decoded_capacity) {
        decoded_.erase(recent_.back());
        recent_.pop_back();
    }
    recent_.push_front(index);
    auto [entry, inserted] = decoded_.emplace(index, std::make_pair(wxBitmap(image), recent_.begin()));
    return &entry->second.first;
}

void ThumbnailGrid::on_paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    DoPrepareDC(dc);
    dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)));
    dc.Clear();
    if (items_.empty())
        return;

    // Les seules rangées visibles.
    int view_x = 0;
    int view_y = 0;
    GetViewStart(&view_x, &view_y);
    int unit_x = 0;
    int unit_y = 0;
    GetScrollPixelsPerUnit(&unit_x, &unit_y);
    const int top = view_y * unit_y;
    const int bottom = top + GetClientSize().GetHeight();
    const auto per_row = static_cast<std::size_t>(columns());
    const auto first = static_cast<std::size_t>(std::max(0, top / cell_height)) * per_row;
    const auto last = std::min(items_.size(), (static_cast<std::size_t>(bottom / cell_height) + 1) * per_row);

    const auto text = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    const auto faint = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
    dc.SetFont(GetFont());
    for (auto index = first; index < last; ++index) {
        const auto box = cell(index);
        const wxRect picture(box.x + (box.width - thumbnail_side) / 2, box.y + 8, thumbnail_side, thumbnail_side);
        if (const auto* image = bitmap(index)) {
            dc.DrawBitmap(*image, picture.x + (picture.width - image->GetWidth()) / 2,
                          picture.y + (picture.height - image->GetHeight()) / 2);
        } else {
            // Aperçu neutre : un cadre et le format.
            dc.SetPen(wxPen(faint));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(picture).Deflate(12), 6);
            dc.SetTextForeground(faint);
            const auto size = dc.GetTextExtent(items_[index].kind);
            dc.DrawText(items_[index].kind, picture.x + (picture.width - size.x) / 2,
                        picture.y + (picture.height - size.y) / 2);
        }
        dc.SetTextForeground(text);
        const auto name = wxControl::Ellipsize(items_[index].name, dc, wxELLIPSIZE_MIDDLE, box.width - 8);
        dc.DrawText(name, box.x + (box.width - dc.GetTextExtent(name).x) / 2, picture.GetBottom() + 6);
        dc.SetTextForeground(faint);
        int line = picture.GetBottom() + 24;
        for (const auto* text_line : {&items_[index].date, &items_[index].origin}) {
            const auto shown = wxControl::Ellipsize(*text_line, dc, wxELLIPSIZE_END, box.width - 8);
            dc.DrawText(shown, box.x + (box.width - dc.GetTextExtent(shown).x) / 2, line);
            line += 18;
        }
    }
}

} // namespace transfertphoto::app
