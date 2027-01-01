#include "recap_dialog.hpp"

#include "labels.hpp"
#include "text.hpp"

#include "core/media_format.hpp"

#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace transfertphoto::app {
namespace {

// Une ligne de l'essai à blanc.
struct Row {
    wxString action;
    wxString file;
    wxString detail; // où il va, ou pourquoi il reste
};

// La liste des lignes, virtuelle : des milliers ne la ralentissent pas.
class RowList final : public wxListCtrl {
public:
    RowList(wxWindow* parent, std::vector<Row> rows)
        : wxListCtrl(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 260),
                     wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL),
          rows_(std::move(rows))
    {
        AppendColumn(fr("Action"), wxLIST_FORMAT_LEFT, 190);
        AppendColumn(fr("Fichier"), wxLIST_FORMAT_LEFT, 300);
        AppendColumn(fr("Vers, ou pourquoi"), wxLIST_FORMAT_LEFT, 330);
        SetItemCount(static_cast<long>(rows_.size()));
    }

    void set_rows(std::vector<Row> rows)
    {
        rows_ = std::move(rows);
        SetItemCount(static_cast<long>(rows_.size()));
        Refresh();
    }

private:
    wxString OnGetItemText(long item, long column) const override
    {
        const auto& row = rows_.at(static_cast<std::size_t>(item));
        return column == 0 ? row.action : column == 1 ? row.file : row.detail;
    }

    std::vector<Row> rows_;
};

const MediaItem& media_of(const Analysis& analysis, const FileRef& file)
{
    return (file.side == Side::source ? analysis.source : analysis.destination).media.at(file.index);
}

wxString path_of(const Analysis& analysis, const FileRef& file)
{
    return fr(media_of(analysis, file).entry.relative_path);
}

wxString path_of(const Analysis& analysis, const CompanionRef& companion)
{
    return fr(media_of(analysis, companion.carrier).companions.at(companion.index).entry.relative_path);
}

wxString side_text(Side side)
{
    return side == Side::source ? fr("source") : fr("destination");
}

std::string file_name(const std::string& relative_path)
{
    const auto slash = relative_path.rfind('/');
    return slash == std::string::npos ? relative_path : relative_path.substr(slash + 1);
}

// « 3 photos », « 1 photo », et « 0 photo » à la française.
wxString count_text(std::size_t count, const char* one, const char* many)
{
    wxString text;
    text << count << " " << fr(count <= 1 ? one : many);
    return text;
}

// Ce que montre l'essai à blanc, selon le sort choisi pour les photos
// écartées des séries.
struct Composition {
    std::vector<Row> rows;
    wxString summary;
    bool source_permanent = false;
    bool destination_permanent = false;
    std::size_t permanent_count = 0;
    bool nothing_to_do = false;
};

Composition compose(const TransferSession& session, const TransferPlan& plan, const TransferOptions& options,
                    const Source& source, const Source& destination)
{
    const auto& analysis = session.analysis();
    const bool moving = options.mode == TransferMode::move;
    const bool trashing = moving && options.trash_set_aside;
    Composition result;
    const auto deletions = planned_deletions(plan, options);
    // Une suppression sur un volume sans corbeille est définitive.
    const bool source_permanent = deletions.source > 0 && !source.has_trash();
    const bool destination_permanent = deletions.destination > 0 && !destination.has_trash();
    result.source_permanent = source_permanent;
    result.destination_permanent = destination_permanent;
    result.permanent_count =
        (source_permanent ? deletions.source : 0) + (destination_permanent ? deletions.destination : 0);
    result.nothing_to_do = plan.operations.empty() && deletions.source + deletions.destination == 0;
    const auto deletion_kind = [&](Side side) {
        return (side == Side::source ? source_permanent : destination_permanent) ? fr("Supprimer, définitivement")
                                                                                 : fr("Mettre à la corbeille");
    };

    // Les lignes, dans l'ordre où les choses se feront : le ménage, puis le
    // transfert, puis les écartées des séries, puis ce qui reste.
    auto& rows = result.rows;
    for (const auto& deletion : plan.duplicates.deletions)
        rows.push_back({deletion_kind(deletion.doomed.side) + " (" + side_text(deletion.doomed.side) + ")",
                        path_of(analysis, deletion.doomed),
                        fr("identique à ") + path_of(analysis, deletion.reference)});
    for (const auto& deletion : plan.duplicates.companion_deletions)
        rows.push_back({deletion_kind(deletion.doomed.carrier.side) + " (" + side_text(deletion.doomed.carrier.side)
                            + ")",
                        path_of(analysis, deletion.doomed), fr("identique à ") + path_of(analysis, deletion.twin)});

    std::size_t renamed = 0;
    std::size_t to_sort = 0;
    for (const auto& operation : plan.operations) {
        const auto& item = analysis.source.media.at(operation.media_index);
        auto target = fr(operation.folder.empty() ? operation.name : operation.folder + "/" + operation.name);
        if (!operation.companion_names.empty())
            target << " (+ " << count_text(operation.companion_names.size(), "accompagnant", "accompagnants") << ")";
        rows.push_back({moving ? fr("Déplacer") : fr("Copier"), fr(item.entry.relative_path), target});
        renamed += operation.name != file_name(item.entry.relative_path) ? 1 : 0;
        to_sort += operation.folder.starts_with("__A_TRIER__") ? 1 : 0;
    }

    // Les écartées des séries : à la corbeille après le transfert, si une
    // photo gardée de leur série est arrivée.
    std::set<std::size_t> set_aside;
    std::size_t to_trash = 0;
    for (const auto& trim : plan.series) {
        for (const auto index : trim.set_aside) {
            set_aside.insert(index);
            const auto& item = analysis.source.media.at(index);
            wxString detail;
            detail << fr("écartée de la série ") << trim.number;
            if (!item.companions.empty())
                detail << " (+ " << count_text(item.companions.size(), "accompagnant", "accompagnants") << ")";
            wxString action = fr("Laisser sur la source");
            if (trashing && !trim.kept.empty()) {
                action = deletion_kind(Side::source) + " (" + side_text(Side::source) + ")";
                detail << fr(", une fois une photo gardée de la série arrivée");
                ++to_trash;
            } else if (trashing) {
                detail << fr(", aucune photo de la série n'est gardée");
            }
            rows.push_back({action, fr(item.entry.relative_path), detail});
        }
    }

    const auto left = [&](const std::vector<std::size_t>& indices, const char* why) {
        for (const auto index : indices)
            if (!set_aside.contains(index))
                rows.push_back({fr("Laisser sur la source"),
                                fr(analysis.source.media.at(index).entry.relative_path), fr(why)});
    };
    // Une copie qui n'est pas transférée l'est parce que la destination en a
    // une, ou parce qu'une autre copie de la source part à sa place.
    std::set<std::size_t> already_there;
    for (const auto& group : session.duplicates().groups) {
        if (std::ranges::any_of(group.members, [](const FileRef& file) { return file.side == Side::destination; }))
            for (const auto& member : group.members)
                if (member.side == Side::source)
                    already_there.insert(member.index);
    }
    std::vector<std::size_t> already;
    std::vector<std::size_t> twins;
    for (const auto index : plan.duplicates.not_transferred)
        (already_there.contains(index) ? already : twins).push_back(index);
    left(already, "déjà dans la destination");
    left(twins, "une copie identique part à sa place");
    left(plan.skipped_for_date, "date invraisemblable : ne pas la transférer");
    left(plan.not_selected, "désélectionnée");
    for (const auto& companion : plan.duplicates.companions_left)
        rows.push_back({fr("Laisser sur place"), path_of(analysis, companion),
                        fr("accompagnant d'une copie supprimée, sans copie identique à côté de celle qui reste")});

    // Le résumé.
    std::size_t photos = 0;
    std::size_t videos = 0;
    for (const auto& operation : plan.operations)
        (kind_of(analysis.source.media.at(operation.media_index).format) == MediaKind::photo ? photos : videos) += 1;
    auto& summary = result.summary;
    summary << (moving ? fr("Déplacer : chaque original n'est supprimé de la source qu'une fois sa copie relue "
                            "et trouvée identique.")
                       : fr("Copier : la source reste telle quelle."))
            << "\n";
    summary << fr("À transférer : ") << count_text(photos, "photo", "photos") << ", "
            << count_text(videos, "vidéo", "vidéos") << ", "
            << count_text(plan.companions, "accompagnant", "accompagnants") << fr(" — ")
            << human_bytes(plan.bytes_to_write) << "\n";
    summary << (options.sort_by_date ? fr("Classées par date, dans AAAA/MM/JJ.") : fr("À plat, sans classement."));
    if (to_sort > 0)
        summary << " " << to_sort << fr(" dans __A_TRIER__.");
    if (renamed > 0)
        summary << " " << count_text(renamed, "renommée", "renommées") << fr(" pour ne rien écraser.");
    summary << "\n";
    summary << fr("Espace libre en destination : ")
            << (plan.free_space ? human_bytes(*plan.free_space) : fr("inconnu")) << "\n";
    if (deletions.source + deletions.destination > 0) {
        summary << fr("Suppressions : ") << deletions.source << fr(" dans la source")
                << (deletions.source == 0 ? wxString()
                    : source_permanent    ? fr(", définitives (pas de corbeille)")
                                          : fr(", à la corbeille"))
                << ", " << deletions.destination << fr(" dans la destination")
                << (deletions.destination == 0  ? wxString()
                    : destination_permanent     ? fr(", définitives (pas de corbeille)")
                                                : fr(", à la corbeille"))
                << ".\n";
    }
    const auto set_aside_count = plan.set_aside_count();
    if (set_aside_count > 0) {
        summary << fr("Écartées des séries : ") << set_aside_count;
        if (to_trash > 0)
            summary << fr(", dont ") << to_trash
                    << (source_permanent ? fr(" supprimées définitivement") : fr(" à la corbeille"))
                    << fr(" si une photo gardée de leur série arrive");
        else
            summary << fr(", laissées sur la source");
        summary << ".\n";
    }
    const auto selection_left = plan.not_selected.size() - std::min(plan.not_selected.size(), set_aside.size());
    const auto kept_count = plan.duplicates.not_transferred.size() + plan.skipped_for_date.size() + selection_left;
    if (kept_count > 0)
        summary << fr("Laissées sur la source : ") << already.size() << fr(" déjà dans la destination, ")
                << count_text(twins.size(), "doublon", "doublons") << fr(" d'une photo transférée, ")
                << count_text(plan.skipped_for_date.size(), "écartée", "écartées") << fr(" pour sa date, ")
                << count_text(selection_left, "désélectionnée", "désélectionnées") << ".";
    summary.Trim();
    return result;
}

} // namespace

std::optional<Launch> show_recap(wxWindow* parent, const TransferSession& session, const TransferPlan& plan,
                                 const Source& source, const Source& destination)
{
    auto options = session.options();
    const bool moving = options.mode == TransferMode::move;
    // Rien de mémorisé : on repart de « laisser » à chaque récapitulatif.
    options.trash_set_aside = false;
    auto composition = compose(session, plan, options, source, destination);

    wxDialog dialog(parent, wxID_ANY, fr("Récapitulatif"), wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* heading = new wxStaticText(&dialog, wxID_ANY, fr("Essai à blanc : rien n'est encore fait."));
    heading->SetFont(heading->GetFont().Bold());
    layout->Add(heading, 0, wxALL, 12);
    auto* summary = new wxStaticText(&dialog, wxID_ANY, composition.summary);
    layout->Add(summary, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

    // Le sort des écartées des séries ne se demande qu'en déplacement : en
    // copie, la source reste telle quelle.
    wxRadioButton* leave = nullptr;
    wxRadioButton* trash = nullptr;
    if (moving && plan.set_aside_count() > 0) {
        auto* choice = new wxBoxSizer(wxHORIZONTAL);
        wxString label;
        label << fr("Photos écartées des séries (") << plan.set_aside_count() << ") :";
        choice->Add(new wxStaticText(&dialog, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        leave = new wxRadioButton(&dialog, wxID_ANY, fr("les laisser sur la source"), wxDefaultPosition,
                                  wxDefaultSize, wxRB_GROUP);
        trash = new wxRadioButton(&dialog, wxID_ANY, fr("les mettre à la corbeille"));
        trash->SetToolTip(fr("Après le transfert, et seulement pour une série dont une photo gardée est arrivée ; "
                             "leurs accompagnants partent avec elles."));
        leave->SetValue(true);
        choice->Add(leave, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        choice->Add(trash, 0, wxALIGN_CENTER_VERTICAL);
        layout->Add(choice, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    }

    auto* warning = new wxStaticText(&dialog, wxID_ANY, wxString());
    warning->SetForegroundColour(wxColour(200, 40, 40));
    warning->SetFont(warning->GetFont().Bold());
    layout->Add(warning, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

    auto* list = new RowList(&dialog, composition.rows);
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);

    auto* footer = new wxBoxSizer(wxHORIZONTAL);
    footer->AddStretchSpacer();
    footer->Add(new wxButton(&dialog, wxID_CANCEL, fr("Annuler")), 0, wxRIGHT, 8);
    auto* launch = new wxButton(&dialog, wxID_OK, fr("Lancer"));
    footer->Add(launch, 0);
    layout->Add(footer, 0, wxEXPAND | wxALL, 12);

    // Ce qui empêche de lancer, selon la composition du moment.
    const auto show_blocker = [&] {
        wxString blocker;
        if (!plan.enough_space())
            blocker << fr("Pas assez de place en destination : il manque ")
                    << human_bytes(plan.bytes_to_write - plan.free_space.value_or(0)) << ".";
        else if (composition.nothing_to_do)
            blocker = fr("Rien à faire.");
        warning->SetLabel(blocker);
        warning->Show(!blocker.empty());
        launch->Enable(blocker.empty());
    };
    show_blocker();

    const auto on_choice = [&](wxCommandEvent&) {
        options.trash_set_aside = trash->GetValue();
        composition = compose(session, plan, options, source, destination);
        summary->SetLabel(composition.summary);
        list->set_rows(composition.rows);
        show_blocker();
        dialog.Layout();
    };
    if (trash != nullptr) {
        leave->Bind(wxEVT_RADIOBUTTON, on_choice);
        trash->Bind(wxEVT_RADIOBUTTON, on_choice);
    }

    Launch result;
    launch->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        const auto permanent_count = composition.permanent_count;
        const bool source_permanent = composition.source_permanent;
        const bool destination_permanent = composition.destination_permanent;
        if (permanent_count > 0) {
            // Deux confirmations, et l'on peut encore renoncer à chacune.
            wxString where = source_permanent && destination_permanent ? fr("Ni la source ni la destination n'ont")
                             : source_permanent                       ? fr("La source n'a pas")
                                                                      : fr("La destination n'a pas");
            wxString first;
            first << where << fr(" de corbeille (téléphone, carte mémoire, clé, partage réseau…).\n\n")
                  << count_text(permanent_count, "fichier y sera supprimé", "fichiers y seront supprimés")
                  << fr(" définitivement, sans retour possible.");
            if (moving && source_permanent)
                first << fr("\nUn original n'est supprimé qu'une fois sa copie relue et trouvée identique.");
            if (options.trash_set_aside && source_permanent)
                first << fr("\nLes photos écartées d'une série ne le sont qu'une fois une photo gardée de cette "
                            "série arrivée.");
            // Déjà dit après l'analyse, redit ici : ensuite, il sera trop tard.
            if (source_permanent && source.may_convert_photos())
                first << "\n\n" << fr("Attention : ") << conversion_text(fr(source.display_name()))
                      << fr(" L'original serait alors perdu, et seule sa copie JPEG resterait.\n")
                      << keep_originals_text();
            wxMessageDialog ask_first(&dialog, first, fr("Suppression définitive"),
                                      wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
            ask_first.SetYesNoLabels(fr("Continuer"), fr("Annuler"));
            if (ask_first.ShowModal() != wxID_YES)
                return;
            wxString second;
            second << fr("Dernière confirmation.\n\nSupprimer définitivement ")
                   << count_text(permanent_count, "fichier ?", "fichiers ?");
            wxMessageDialog ask_second(&dialog, second, fr("Suppression définitive"),
                                       wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
            ask_second.SetYesNoLabels(fr("Supprimer définitivement"), fr("Annuler"));
            if (ask_second.ShowModal() != wxID_YES)
                return;
            result.permanent_deletion_confirmed = true;
        }
        result.trash_set_aside = options.trash_set_aside;
        dialog.EndModal(wxID_OK);
    });

    dialog.SetSizerAndFit(layout);
    dialog.SetSize(wxSize(std::max(dialog.GetSize().x, 860), dialog.GetSize().y));
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK)
        return std::nullopt;
    return result;
}

} // namespace transfertphoto::app
