#include "thumbnail_grid.hpp"

#include "text.hpp"
#include "thumbnails.hpp"

#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/renderer.h>
#include <wx/settings.h>
#include <wx/utils.h>

#include <algorithm>

namespace transfertphoto::app {
namespace {

constexpr int cell_width = thumbnail_side + 24;
constexpr int cell_height = thumbnail_side + 70;
constexpr int badge_side = 18;
constexpr std::size_t decoded_capacity = 400;

// Les marques d'anomalie, lisibles sur fond clair comme sur fond sombre.
const wxColour warning_colour(230, 126, 34);
const wxColour duplicate_colour(52, 120, 200);
const wxColour series_colour(142, 68, 173);

wxColour blend(const wxColour& over, const wxColour& under, double alpha)
{
    const auto mix = [alpha](unsigned char a, unsigned char b) {
        return static_cast<unsigned char>(a * alpha + b * (1.0 - alpha));
    };
    return {mix(over.Red(), under.Red()), mix(over.Green(), under.Green()), mix(over.Blue(), under.Blue())};
}

} // namespace

ThumbnailGrid::ThumbnailGrid(wxWindow* parent)
    : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                       wxVSCROLL | wxBORDER_THEME | wxWANTS_CHARS)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetScrollRate(0, 20);
    Bind(wxEVT_PAINT, &ThumbnailGrid::on_paint, this);
    Bind(wxEVT_SIZE, &ThumbnailGrid::on_size, this);
    Bind(wxEVT_LEFT_DOWN, &ThumbnailGrid::on_left_down, this);
    Bind(wxEVT_LEFT_DCLICK, &ThumbnailGrid::on_double_click, this);
    Bind(wxEVT_MOTION, &ThumbnailGrid::on_motion, this);
    // La molette fait défiler les cases sous une souris immobile : l'infobulle
    // doit suivre la case qui est venue sous elle.
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& event) {
        update_hover_after_scroll();
        event.Skip();
    });
    for (const auto type : {wxEVT_SCROLLWIN_TOP, wxEVT_SCROLLWIN_BOTTOM, wxEVT_SCROLLWIN_LINEUP,
                            wxEVT_SCROLLWIN_LINEDOWN, wxEVT_SCROLLWIN_PAGEUP, wxEVT_SCROLLWIN_PAGEDOWN,
                            wxEVT_SCROLLWIN_THUMBTRACK, wxEVT_SCROLLWIN_THUMBRELEASE})
        Bind(type, [this](wxScrollWinEvent& event) {
            update_hover_after_scroll();
            event.Skip();
        });
    Bind(wxEVT_KEY_DOWN, &ThumbnailGrid::on_key, this);
    // La case du clavier ne se montre que quand la grille a la main.
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& event) { Refresh(); event.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& event) { Refresh(); event.Skip(); });
}

void ThumbnailGrid::set_items(std::vector<GridItem> items)
{
    items_ = std::move(items);
    selected_.assign(items_.size(), true);
    series_.clear();
    focus_ = 0;
    anchor_ = 0;
    hovered_.reset();
    before_click_.reset();
    UnsetToolTip();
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
    refresh_cell(index);
}

std::size_t ThumbnailGrid::selected_count() const
{
    return static_cast<std::size_t>(std::count(selected_.begin(), selected_.end(), true));
}

void ThumbnailGrid::select_all(bool selected)
{
    before_click_.reset();
    selected_.assign(items_.size(), selected);
    changed();
}

void ThumbnailGrid::set_selected(std::size_t index, bool selected)
{
    if (index >= items_.size() || selected_[index] == selected)
        return;
    before_click_.reset();
    selected_[index] = selected;
    changed();
}

void ThumbnailGrid::set_series(std::vector<SeriesMark> marks)
{
    series_ = std::move(marks);
    // L'infobulle de la case survolée dit peut-être une série qui a changé.
    if (hovered_) {
        hovered_.reset();
        UnsetToolTip();
        update_hover(ScreenToClient(wxGetMousePosition()));
    }
    Refresh();
}

void ThumbnailGrid::show_item(std::size_t index)
{
    if (index < items_.size())
        set_focus_item(index);
}

void ThumbnailGrid::changed()
{
    Refresh();
    if (on_selection_changed)
        on_selection_changed();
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

wxRect ThumbnailGrid::check_box(std::size_t index) const
{
    const auto box = cell(index);
    const auto size = wxRendererNative::Get().GetCheckBoxSize(const_cast<ThumbnailGrid*>(this));
    return {box.x + 6, box.y + 6, size.x, size.y};
}

std::optional<std::size_t> ThumbnailGrid::hit(const wxPoint& window_point) const
{
    const auto point = CalcUnscrolledPosition(window_point);
    if (point.x < 0 || point.y < 0)
        return std::nullopt;
    const auto per_row = columns();
    const int column = point.x / cell_width;
    if (column >= per_row)
        return std::nullopt;
    const auto index = static_cast<std::size_t>(point.y / cell_height) * static_cast<std::size_t>(per_row)
                       + static_cast<std::size_t>(column);
    if (index >= items_.size())
        return std::nullopt;
    return index;
}

void ThumbnailGrid::refresh_cell(std::size_t index)
{
    const auto box = cell(index);
    RefreshRect(wxRect(CalcScrolledPosition(box.GetTopLeft()), box.GetSize()));
}

void ThumbnailGrid::make_visible(std::size_t index)
{
    int unit_x = 0;
    int unit_y = 0;
    GetScrollPixelsPerUnit(&unit_x, &unit_y);
    if (unit_y <= 0)
        return;
    int view_x = 0;
    int view_y = 0;
    GetViewStart(&view_x, &view_y);
    const int top = view_y * unit_y;
    const int height = GetClientSize().GetHeight();
    const auto box = cell(index);
    if (box.y < top)
        Scroll(-1, box.y / unit_y);
    else if (box.GetBottom() >= top + height)
        Scroll(-1, (box.GetBottom() + 1 - height + unit_y - 1) / unit_y);
}

void ThumbnailGrid::set_focus_item(std::size_t index)
{
    refresh_cell(focus_);
    focus_ = index;
    make_visible(index);
    refresh_cell(index);
}

void ThumbnailGrid::select_range(std::size_t from, std::size_t to, bool keep_others)
{
    if (!keep_others)
        selected_.assign(items_.size(), false);
    for (auto index = std::min(from, to); index <= std::max(from, to); ++index)
        selected_[index] = true;
}

void ThumbnailGrid::on_left_down(wxMouseEvent& event)
{
    SetFocus();
    const auto index = hit(event.GetPosition());
    if (!index) {
        // Un clic à côté ne change rien à la sélection : elle dit ce qui sera
        // transféré, on ne la perd pas par mégarde.
        event.Skip();
        return;
    }
    const auto point = CalcUnscrolledPosition(event.GetPosition());
    if (check_box(*index).Inflate(3).Contains(point) || (event.ControlDown() && !event.ShiftDown())) {
        before_click_.reset();
        selected_[*index] = !selected_[*index];
        anchor_ = *index;
    } else if (event.ShiftDown()) {
        before_click_.reset();
        select_range(anchor_, *index, event.ControlDown());
    } else {
        auto only = std::vector<bool>(items_.size(), false);
        only[*index] = true;
        // Sous GTK, le second clic d'un double-clic arrive aussi ici : il ne
        // change plus rien, et la sélection d'avant reste gardée.
        if (only != selected_)
            before_click_.emplace(*index, std::exchange(selected_, std::move(only)));
        anchor_ = *index;
    }
    set_focus_item(*index);
    changed();
}

void ThumbnailGrid::on_double_click(wxMouseEvent& event)
{
    const auto index = hit(event.GetPosition());
    if (!index) {
        event.Skip();
        return;
    }
    const auto point = CalcUnscrolledPosition(event.GetPosition());
    if (check_box(*index).Inflate(3).Contains(point)) {
#ifndef __WXGTK__
        // Le second clic d'un double-clic n'arrive qu'ici, sauf sous GTK qui
        // l'envoie aussi comme un clic simple : la case revient où elle était.
        selected_[*index] = !selected_[*index];
        changed();
#endif
        return;
    }
    if (before_click_ && before_click_->first == *index) {
        selected_ = std::move(before_click_->second);
        before_click_.reset();
        changed();
    }
    if (on_open)
        on_open(*index);
}

void ThumbnailGrid::on_motion(wxMouseEvent& event)
{
    event.Skip();
    update_hover(event.GetPosition());
}

void ThumbnailGrid::update_hover(const wxPoint& window_point)
{
    const auto index = GetClientRect().Contains(window_point) ? hit(window_point) : std::nullopt;
    if (index == hovered_)
        return;
    hovered_ = index;
    if (!index) {
        UnsetToolTip();
        return;
    }
    const auto& item = items_[*index];
    wxString tip = item.name + "\n" + item.date + " (" + item.origin + ")";
    if (!item.remarks.empty())
        tip += "\n" + item.remarks;
    if (*index < series_.size() && series_[*index].number != 0) {
        const auto& mark = series_[*index];
        tip << "\n" << fr("Série ") << mark.number << fr(" : ") << mark.shots << fr(" prises de vue qui se suivent et se ressemblent");
    }
    SetToolTip(tip);
}

void ThumbnailGrid::update_hover_after_scroll()
{
    // Le défilement n'est pas encore fait quand l'événement arrive.
    CallAfter([this] { update_hover(ScreenToClient(wxGetMousePosition())); });
}

void ThumbnailGrid::on_key(wxKeyEvent& event)
{
    if (items_.empty()) {
        event.Skip();
        return;
    }
    const auto count = static_cast<long long>(items_.size());
    const auto per_row = static_cast<long long>(columns());
    const auto page = std::max(1LL, static_cast<long long>(GetClientSize().GetHeight() / cell_height)) * per_row;
    const auto current = static_cast<long long>(focus_);
    long long target = current;

    switch (event.GetKeyCode()) {
    case WXK_LEFT:
        target = current - 1;
        break;
    case WXK_RIGHT:
        target = current + 1;
        break;
    case WXK_UP:
        target = current - per_row;
        break;
    case WXK_DOWN:
        target = current + per_row;
        break;
    case WXK_PAGEUP:
        target = current - page;
        break;
    case WXK_PAGEDOWN:
        target = current + page;
        break;
    case WXK_HOME:
        target = 0;
        break;
    case WXK_END:
        target = count - 1;
        break;
    case WXK_SPACE:
        before_click_.reset();
        selected_[focus_] = !selected_[focus_];
        anchor_ = focus_;
        changed();
        return;
    case WXK_RETURN:
    case WXK_NUMPAD_ENTER:
        if (on_open)
            on_open(focus_);
        return;
    default:
        if (event.ControlDown() && event.GetKeyCode() == 'A') {
            select_all(true);
            return;
        }
        event.Skip();
        return;
    }

    const auto index = static_cast<std::size_t>(std::clamp(target, 0LL, count - 1));
    if (event.ShiftDown()) {
        before_click_.reset();
        select_range(anchor_, index, false);
        set_focus_item(index);
        changed();
    } else {
        // Se déplacer ne change pas la sélection.
        anchor_ = index;
        set_focus_item(index);
    }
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

const wxBitmap* ThumbnailGrid::bitmap(std::size_t index, bool dimmed)
{
    auto found = decoded_.find(index);
    if (found != decoded_.end()) {
        recent_.splice(recent_.begin(), recent_, found->second.recent);
    } else {
        const auto& jpeg = items_[index].jpeg;
        if (jpeg.empty())
            return nullptr;
        wxMemoryInputStream stream(jpeg.data(), jpeg.size());
        wxImage image;
        const wxLogNull quiet;
        if (!image.LoadFile(stream, wxBITMAP_TYPE_JPEG))
            return nullptr;
        if (decoded_.size() >= decoded_capacity) {
            decoded_.erase(recent_.back());
            recent_.pop_back();
        }
        recent_.push_front(index);
        found = decoded_.emplace(index, Decoded{wxBitmap(image), {}, recent_.begin()}).first;
    }
    auto& entry = found->second;
    if (!dimmed)
        return &entry.normal;
    if (!entry.dimmed.IsOk())
        entry.dimmed = wxBitmap(entry.normal.ConvertToImage().ConvertToDisabled());
    return &entry.dimmed;
}

void ThumbnailGrid::on_paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    DoPrepareDC(dc);
    const auto window = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
    dc.SetBackground(wxBrush(window));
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
    const auto highlight = wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT);
    const auto selected_fill = blend(highlight, window, 0.22);
    auto badge_font = GetFont().Bold();
    auto& renderer = wxRendererNative::Get();

    for (auto index = first; index < last; ++index) {
        const auto& item = items_[index];
        const bool selected = selected_[index];
        const auto box = cell(index);

        if (selected) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(selected_fill));
            dc.DrawRoundedRectangle(wxRect(box).Deflate(2), 6);
        }
        if (index == focus_ && HasFocus()) {
            dc.SetPen(wxPen(highlight, 2));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(box).Deflate(2), 6);
        }

        dc.SetFont(GetFont());
        const wxRect picture(box.x + (box.width - thumbnail_side) / 2, box.y + 8, thumbnail_side, thumbnail_side);
        if (const auto* image = bitmap(index, !selected)) {
            dc.DrawBitmap(*image, picture.x + (picture.width - image->GetWidth()) / 2,
                          picture.y + (picture.height - image->GetHeight()) / 2);
        } else {
            // Aperçu neutre : un cadre et le format.
            dc.SetPen(wxPen(faint));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(picture).Deflate(12), 6);
            dc.SetTextForeground(faint);
            const auto size = dc.GetTextExtent(item.kind);
            dc.DrawText(item.kind, picture.x + (picture.width - size.x) / 2, picture.y + (picture.height - size.y) / 2);
        }

        // Le cadre et le numéro d'une série, autour de la vignette et en bas à
        // gauche.
        if (index < series_.size() && series_[index].number != 0) {
            dc.SetPen(wxPen(series_colour, 2));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(picture).Inflate(3), 4);
            dc.SetFont(badge_font);
            wxString number;
            number << series_[index].number;
            const auto size = dc.GetTextExtent(number);
            const wxRect pill(picture.x - 3, picture.GetBottom() + 4 - badge_side,
                              std::max(badge_side, size.x + 10), badge_side);
            dc.SetPen(*wxWHITE_PEN);
            dc.SetBrush(wxBrush(series_colour));
            dc.DrawRoundedRectangle(pill, badge_side / 2.0);
            dc.SetTextForeground(*wxWHITE);
            dc.DrawText(number, pill.x + (pill.width - size.x) / 2, pill.y + (pill.height - size.y) / 2);
            dc.SetFont(GetFont());
        }

        // La case à cocher : ce qui sera transféré.
        renderer.DrawCheckBox(this, dc, check_box(index), selected ? int{wxCONTROL_CHECKED} : 0);

        // Les marques d'anomalie, en haut à droite de la vignette.
        dc.SetFont(badge_font);
        int badge_x = box.GetRight() - 6 - badge_side;
        const auto badge = [&](const wxString& mark, const wxColour& colour) {
            dc.SetPen(*wxWHITE_PEN);
            dc.SetBrush(wxBrush(colour));
            dc.DrawEllipse(badge_x, box.y + 6, badge_side, badge_side);
            dc.SetTextForeground(*wxWHITE);
            const auto size = dc.GetTextExtent(mark);
            dc.DrawText(mark, badge_x + (badge_side - size.x) / 2, box.y + 6 + (badge_side - size.y) / 2);
            badge_x -= badge_side + 4;
        };
        if (item.suspicious_content)
            badge("!", warning_colour);
        if (item.doubtful_date)
            badge("?", warning_colour);
        if (item.duplicate)
            badge("=", duplicate_colour);
        dc.SetFont(GetFont());

        dc.SetTextForeground(text);
        const auto name = wxControl::Ellipsize(item.name, dc, wxELLIPSIZE_MIDDLE, box.width - 8);
        dc.DrawText(name, box.x + (box.width - dc.GetTextExtent(name).x) / 2, picture.GetBottom() + 6);
        int line = picture.GetBottom() + 24;
        for (const auto* text_line : {&item.date, &item.origin}) {
            dc.SetTextForeground(item.doubtful_date ? warning_colour : faint);
            const auto shown = wxControl::Ellipsize(*text_line, dc, wxELLIPSIZE_END, box.width - 8);
            dc.DrawText(shown, box.x + (box.width - dc.GetTextExtent(shown).x) / 2, line);
            line += 18;
        }
    }
}

} // namespace transfertphoto::app
