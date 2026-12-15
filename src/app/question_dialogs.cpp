#include "question_dialogs.hpp"

#include "labels.hpp"
#include "text.hpp"
#include "thumbnails.hpp"

#include "core/media_format.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dcmemory.h>
#include <wx/dialog.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/radiobox.h>
#include <wx/radiobut.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

namespace transfertphoto::app {
namespace {

constexpr int column_width = thumbnail_side + 60;
constexpr int dialog_min_width = 600;

// La vignette au centre d'un carré, ou l'aperçu neutre : toutes les copies
// s'alignent, quelle que soit la forme de leur photo.
wxBitmap preview_bitmap(const FileView& view)
{
    wxBitmap bitmap(thumbnail_side, thumbnail_side);
    wxMemoryDC dc(bitmap);
    dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE)));
    dc.Clear();
    wxImage image;
    if (!view.jpeg.empty()) {
        const wxLogNull quiet;
        wxMemoryInputStream stream(view.jpeg.data(), view.jpeg.size());
        if (!image.LoadFile(stream, wxBITMAP_TYPE_JPEG))
            image = wxImage();
    }
    if (image.IsOk()) {
        dc.DrawBitmap(wxBitmap(image), (thumbnail_side - image.GetWidth()) / 2,
                      (thumbnail_side - image.GetHeight()) / 2);
    } else {
        const auto faint = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        dc.SetPen(wxPen(faint));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(12, 12, thumbnail_side - 24, thumbnail_side - 24, 6);
        dc.SetTextForeground(faint);
        dc.SetFont(*wxNORMAL_FONT);
        const auto size = dc.GetTextExtent(view.kind);
        dc.DrawText(view.kind, (thumbnail_side - size.x) / 2, (thumbnail_side - size.y) / 2);
    }
    dc.SelectObject(wxNullBitmap);
    return bitmap;
}

// Une copie en colonne : d'où elle est, sa vignette, son nom et sa date.
wxBoxSizer* file_column(wxWindow* parent, const FileView& view, const wxString& side)
{
    auto* column = new wxBoxSizer(wxVERTICAL);
    if (!side.empty()) {
        auto* where = new wxStaticText(parent, wxID_ANY, side);
        where->SetFont(where->GetFont().Bold());
        column->Add(where, 0, wxALIGN_CENTER_HORIZONTAL | wxBOTTOM, 4);
    }
    auto* picture = new wxStaticBitmap(parent, wxID_ANY, preview_bitmap(view));
    picture->SetToolTip(view.path);
    column->Add(picture, 0, wxALIGN_CENTER_HORIZONTAL | wxBOTTOM, 4);
    auto* name = new wxStaticText(parent, wxID_ANY, view.name, wxDefaultPosition, wxSize(column_width - 10, -1),
                                  wxALIGN_CENTER_HORIZONTAL | wxST_ELLIPSIZE_MIDDLE);
    name->SetToolTip(view.path);
    column->Add(name, 0, wxALIGN_CENTER_HORIZONTAL);
    auto* date = new wxStaticText(parent, wxID_ANY, view.date, wxDefaultPosition, wxSize(column_width - 10, -1),
                                  wxALIGN_CENTER_HORIZONTAL | wxST_ELLIPSIZE_END);
    date->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    column->Add(date, 0, wxALIGN_CENTER_HORIZONTAL);
    return column;
}

wxString remaining_text(std::size_t remaining)
{
    if (remaining == 0)
        return fr("Dernière question.");
    if (remaining == 1)
        return fr("Encore une question après celle-ci.");
    wxString text;
    text << fr("Encore ") << remaining << fr(" questions après celle-ci.");
    return text;
}

// Le bas d'un dialogue : où l'on en est, renoncer ou continuer.
void add_footer(wxDialog& dialog, wxBoxSizer* layout, std::size_t remaining)
{
    // Assez large pour que rien ne se coupe.
    layout->SetMinSize(wxSize(dialog_min_width, -1));
    auto* footer = new wxBoxSizer(wxHORIZONTAL);
    auto* left = new wxStaticText(&dialog, wxID_ANY, remaining_text(remaining));
    left->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    footer->Add(left, 1, wxALIGN_CENTER_VERTICAL);
    // Renoncer garde les réponses déjà données.
    footer->Add(new wxButton(&dialog, wxID_CANCEL, fr("Arrêter là")), 0, wxRIGHT, 8);
    auto* next = new wxButton(&dialog, wxID_OK, fr("Continuer"));
    next->SetDefault();
    footer->Add(next, 0);
    layout->Add(footer, 0, wxEXPAND | wxALL, 12);
}

// Le rang du choix à présélectionner : la réponse déjà donnée si elle est
// offerte, sinon le choix par défaut.
template <typename Choice>
int preselected_index(const std::vector<Choice>& choices, std::optional<Choice> current, Choice fallback)
{
    for (const auto wanted : {current, std::optional<Choice>(fallback)}) {
        if (!wanted)
            continue;
        if (const auto found = std::ranges::find(choices, *wanted); found != choices.end())
            return static_cast<int>(found - choices.begin());
    }
    return 0;
}

wxString date_folder(const LocalDateTime& date)
{
    char text[16];
    std::snprintf(text, sizeof text, "%04d/%02u/%02u", date.year, date.month, date.day);
    return fr(text);
}

// « photo » ou « vidéo » : les deux sont féminins, le reste de la phrase
// ne change pas.
wxString media_noun(const TransferSession& session, FileRef file)
{
    const auto& analysis = session.analysis();
    const auto& item = (file.side == Side::source ? analysis.source : analysis.destination).media.at(file.index);
    return kind_of(item.format) == MediaKind::video ? fr("vidéo") : fr("photo");
}

} // namespace

bool ask_duplicate(wxWindow* parent, TransferSession& session, const PendingQuestion& question, const FileViewer& view,
                   std::size_t remaining)
{
    const auto& group = session.duplicates().groups.at(question.group);
    const auto mode = session.options().mode;
    auto& answers = session.duplicate_answers();
    const auto own = question.group < answers.groups.size() ? answers.groups[question.group] : GroupAnswers{};
    const auto situation = question.situation;

    // Les copies en jeu : toutes entre source et destination, celles du côté
    // concerné sinon.
    std::vector<FileRef> shown;
    std::size_t in_source = 0;
    for (const auto& member : group.members) {
        in_source += member.side == Side::source ? 1 : 0;
        if (situation == DuplicateSituation::between
            || (situation == DuplicateSituation::within_source) == (member.side == Side::source))
            shown.push_back(member);
    }

    const auto between = between_choices(mode);
    const auto within_source = within_source_choices(mode);
    const auto within_destination = within_destination_choices();

    wxString title;
    wxString header;
    wxString pick_label;
    wxArrayString labels;
    int selected = 0;
    std::optional<FileRef> kept;
    switch (situation) {
    case DuplicateSituation::between:
        title = fr("Doublon entre la source et la destination");
        if (in_source == 1)
            header = fr("Cette ") + media_noun(session, shown.front()) + fr(" est déjà dans la destination.");
        else
            header << fr("Ces ") << in_source << fr(" copies identiques de la source sont déjà dans la destination.");
        for (const auto choice : between)
            labels.Add(choice_text(choice));
        selected = preselected_index(between, own.between ? own.between : answers.all_between, BetweenChoice::skip);
        break;
    case DuplicateSituation::within_source:
        title = fr("Doublon dans la source");
        header << fr("La source contient ") << shown.size() << fr(" copies identiques de cette ")
               << media_noun(session, shown.front()) << ".";
        pick_label = fr("Transférer celle-ci");
        for (const auto choice : within_source)
            labels.Add(choice_text(choice, mode));
        selected = preselected_index(within_source, own.within_source ? own.within_source : answers.all_within_source,
                                     WithinSourceChoice::transfer_one);
        kept = own.source_kept ? *own.source_kept : preselected_source_copy(group);
        break;
    case DuplicateSituation::within_destination:
        title = fr("Doublon dans la destination");
        header << fr("La destination contient ") << shown.size() << fr(" copies identiques de cette ")
               << media_noun(session, shown.front()) << ".";
        pick_label = fr("Garder celle-ci");
        for (const auto choice : within_destination)
            labels.Add(choice_text(choice));
        // Par défaut, rien n'est supprimé.
        selected = preselected_index(within_destination,
                                     own.within_destination ? own.within_destination : answers.all_within_destination,
                                     WithinDestinationChoice::leave);
        kept = own.destination_kept ? *own.destination_kept
                                    : preselected_destination_copy(group, session.analysis().destination,
                                                                   session.analysis().destination_date());
        break;
    }

    wxDialog dialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* heading = new wxStaticText(&dialog, wxID_ANY, header);
    heading->SetFont(heading->GetFont().Bold());
    layout->Add(heading, 0, wxALL, 12);
    auto* detail = new wxStaticText(&dialog, wxID_ANY,
                                    fr("Même contenu à l'octet près, ") + human_bytes(group.size) + fr(" chacune."));
    layout->Add(detail, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

    // Les copies côte à côte, avec de quoi choisir celle qui reste.
    auto* copies = new wxScrolledWindow(&dialog, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxHSCROLL);
    copies->SetScrollRate(20, 0);
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    std::vector<std::pair<wxRadioButton*, FileRef>> picks;
    for (const auto& file : shown) {
        const auto side = situation == DuplicateSituation::between
                              ? (file.side == Side::source ? fr("Source") : fr("Destination"))
                              : wxString();
        auto* column = file_column(copies, view(file), side);
        if (!pick_label.empty()) {
            auto* pick = new wxRadioButton(copies, wxID_ANY, pick_label, wxDefaultPosition, wxDefaultSize,
                                           picks.empty() ? wxRB_GROUP : 0);
            pick->SetValue(kept && *kept == file);
            column->Add(pick, 0, wxALIGN_CENTER_HORIZONTAL | wxTOP, 4);
            picks.emplace_back(pick, file);
        }
        row->Add(column, 0, wxALL, 6);
    }
    copies->SetSizer(row);
    copies->FitInside();
    const auto visible = static_cast<int>(std::min<std::size_t>(shown.size(), 4));
    copies->SetMinSize(wxSize(visible * (column_width + 12), row->CalcMin().y + 20));
    layout->Add(copies, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);

    auto* choices = new wxRadioBox(&dialog, wxID_ANY, fr("Que faire ?"), wxDefaultPosition, wxDefaultSize, labels, 1,
                                   wxRA_SPECIFY_COLS);
    choices->SetSelection(selected);
    layout->Add(choices, 0, wxEXPAND | wxALL, 12);
    auto* apply_all = new wxCheckBox(&dialog, wxID_ANY, fr("Appliquer à tous les doublons semblables de ce transfert"));
    layout->Add(apply_all, 0, wxLEFT | wxRIGHT, 12);
    add_footer(dialog, layout, remaining);

    // Choisir la copie n'a de sens que si une seule part ou reste.
    const auto update_picks = [&] {
        const auto index = static_cast<std::size_t>(choices->GetSelection());
        const bool picking = (situation == DuplicateSituation::within_source
                              && within_source[index] != WithinSourceChoice::transfer_all)
                             || (situation == DuplicateSituation::within_destination
                                 && within_destination[index] == WithinDestinationChoice::keep_one);
        for (auto& [pick, file] : picks)
            pick->Enable(picking);
    };
    choices->Bind(wxEVT_RADIOBOX, [&](wxCommandEvent&) { update_picks(); });
    update_picks();

    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK)
        return false;

    if (answers.groups.size() <= question.group)
        answers.groups.resize(question.group + 1);
    auto& mine = answers.groups[question.group];
    const auto index = static_cast<std::size_t>(choices->GetSelection());
    const bool all = apply_all->GetValue();
    std::optional<FileRef> picked;
    for (const auto& [pick, file] : picks)
        if (pick->GetValue())
            picked = file;
    switch (situation) {
    case DuplicateSituation::between:
        mine.between = between[index];
        if (all)
            answers.all_between = between[index];
        break;
    case DuplicateSituation::within_source:
        mine.within_source = within_source[index];
        mine.source_kept = picked;
        if (all)
            answers.all_within_source = within_source[index];
        break;
    case DuplicateSituation::within_destination:
        mine.within_destination = within_destination[index];
        mine.destination_kept = picked;
        if (all)
            answers.all_within_destination = within_destination[index];
        break;
    }
    return true;
}

bool ask_date(wxWindow* parent, TransferSession& session, std::size_t media_index, const FileView& view,
              std::size_t remaining)
{
    const auto& analysis = session.analysis();
    const auto& dates = analysis.source_dating.media.at(media_index);
    const auto& verdict = analysis.verdicts.at(media_index);
    const auto& retained = dates.retained();
    const bool sorted = session.options().sort_by_date;
    auto& answers = session.date_answers();
    const auto own = media_index < answers.media.size() ? answers.media[media_index] : std::nullopt;

    const auto offered = verdict.choices();
    wxArrayString labels;
    for (const auto choice : offered) {
        switch (choice) {
        case ImplausibleDateChoice::use_next: {
            const auto& next = dates.candidates[*verdict.replacement];
            labels.Add(fr("Prendre la date suivante vraisemblable : ") + date_text(next) + " ("
                       + origin_text(next.origin) + ")");
            break;
        }
        case ImplausibleDateChoice::keep:
            labels.Add(sorted ? fr("Garder cette date, et la classer dans ") + date_folder(retained.value)
                              : fr("Garder cette date"));
            break;
        case ImplausibleDateChoice::to_sort:
            labels.Add(sorted ? fr("La mettre à part, dans __A_TRIER__/") + date_folder(retained.value)
                              : fr("La mettre à part, dans __A_TRIER__"));
            break;
        case ImplausibleDateChoice::skip:
            labels.Add(fr("Ne pas la transférer"));
            break;
        }
    }

    wxDialog dialog(parent, wxID_ANY, fr("Date invraisemblable"), wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* body = new wxBoxSizer(wxHORIZONTAL);
    body->Add(file_column(&dialog, view, {}), 0, wxRIGHT, 16);

    auto* facts = new wxBoxSizer(wxVERTICAL);
    auto* heading = new wxStaticText(&dialog, wxID_ANY,
                                     fr("La date de cette ") + media_noun(session, {Side::source, media_index})
                                         + fr(" est invraisemblable : ") + implausible_text(verdict.reasons)
                                         + ".");
    heading->SetFont(heading->GetFont().Bold());
    facts->Add(heading, 0, wxBOTTOM, 8);
    facts->Add(new wxStaticText(&dialog, wxID_ANY,
                                fr("Date retenue : ") + date_text(retained) + " (" + origin_text(retained.origin) + ")"),
               0, wxBOTTOM, 4);
    if (dates.candidates.size() > 1) {
        wxString others = fr("Autres dates trouvées :");
        for (std::size_t i = 1; i < dates.candidates.size(); ++i)
            others << "\n    " << date_text(dates.candidates[i]) << " (" << origin_text(dates.candidates[i].origin)
                   << ")";
        facts->Add(new wxStaticText(&dialog, wxID_ANY, others), 0, wxBOTTOM, 4);
    }
    body->Add(facts, 1, wxEXPAND);
    layout->Add(body, 0, wxEXPAND | wxALL, 12);

    auto* choices = new wxRadioBox(&dialog, wxID_ANY, fr("Que faire ?"), wxDefaultPosition, wxDefaultSize, labels, 1,
                                   wxRA_SPECIFY_COLS);
    choices->SetSelection(preselected_index(offered, own ? own : answers.all, verdict.preselected()));
    layout->Add(choices, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    auto* apply_all =
        new wxCheckBox(&dialog, wxID_ANY, fr("Appliquer à toutes les dates invraisemblables de ce transfert"));
    layout->Add(apply_all, 0, wxLEFT | wxRIGHT, 12);
    add_footer(dialog, layout, remaining);

    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK)
        return false;

    const auto choice = offered[static_cast<std::size_t>(choices->GetSelection())];
    if (answers.media.size() <= media_index)
        answers.media.resize(media_index + 1);
    answers.media[media_index] = choice;
    if (apply_all->GetValue())
        answers.all = choice;
    return true;
}

} // namespace transfertphoto::app
