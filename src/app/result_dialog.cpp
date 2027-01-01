#include "result_dialog.hpp"

#include "labels.hpp"
#include "text.hpp"

#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace transfertphoto::app {
namespace {

struct Row {
    wxString file;
    wxString what;
};

class RowList final : public wxListCtrl {
public:
    RowList(wxWindow* parent, std::vector<Row> rows)
        : wxListCtrl(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 220),
                     wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL),
          rows_(std::move(rows))
    {
        AppendColumn(fr("Fichier"), wxLIST_FORMAT_LEFT, 340);
        AppendColumn(fr("Ce qui s'est passé"), wxLIST_FORMAT_LEFT, 480);
        SetItemCount(static_cast<long>(rows_.size()));
    }

private:
    wxString OnGetItemText(long item, long column) const override
    {
        const auto& row = rows_.at(static_cast<std::size_t>(item));
        return column == 0 ? row.file : row.what;
    }

    std::vector<Row> rows_;
};

wxString with_error(wxString text, const std::error_code& error)
{
    // Le message du système est dans sa langue et son codage à lui.
    if (error)
        text << " (" << wxString(error.message()) << ")";
    return text;
}

wxString copy_text(const CopiedFile& file)
{
    wxString text;
    switch (file.outcome) {
    case CopyResult::Outcome::copied:
        text = fr("arrivée");
        break;
    case CopyResult::Outcome::name_taken:
        text = fr("un autre fichier a pris son nom entre-temps : rien d'écrit");
        break;
    case CopyResult::Outcome::read_failed:
        text = fr("la source n'a pas pu être lue");
        break;
    case CopyResult::Outcome::write_failed:
        text = fr("la destination n'a pas pu être écrite");
        break;
    case CopyResult::Outcome::changed:
        text = fr("la source a changé depuis l'analyse");
        break;
    case CopyResult::Outcome::verify_failed:
        text = fr("la copie relue ne concorde pas : elle a été effacée");
        break;
    case CopyResult::Outcome::interrupted:
        text = fr("arrêtée en cours de copie");
        break;
    case CopyResult::Outcome::source_returned:
        text = fr("la source s'est absentée pendant la copie");
        break;
    }
    return with_error(text, file.error);
}

// Ce qu'on dit d'un fichier qui devait disparaître et qui est resté.
wxString kept_text(DeletionOutcome outcome, const std::error_code& error)
{
    switch (outcome) {
    case DeletionOutcome::trashed:
    case DeletionOutcome::deleted:
        return {};
    case DeletionOutcome::no_trash:
        return fr("gardé : pas de corbeille, et la suppression définitive n'a pas été confirmée");
    case DeletionOutcome::unsupported:
        return fr("gardé : cette source ne permet pas de supprimer");
    case DeletionOutcome::failed:
        return with_error(fr("gardé : la suppression a échoué"), error);
    case DeletionOutcome::unconfirmed:
        return fr("gardé : ce n'est peut-être plus le fichier analysé");
    }
    return {};
}

const MediaItem& media_of(const Analysis& analysis, const FileRef& file)
{
    return (file.side == Side::source ? analysis.source : analysis.destination).media.at(file.index);
}

} // namespace

void show_result(wxWindow* parent, const TransferSession& session, const TransferPlan& plan, const TransferRun& run,
                 const Source& source, const std::filesystem::path& destination_root)
{
    const auto& analysis = session.analysis();
    const auto& report = run.report;
    const bool moving = session.options().mode == TransferMode::move;

    std::vector<Row> rows;
    std::size_t arrived = 0;
    std::size_t originals_trashed = 0;
    std::size_t originals_deleted = 0;
    std::size_t originals_kept = 0;
    const auto original = [&](const CopiedFile& file) {
        if (!file.source_deletion)
            return;
        switch (*file.source_deletion) {
        case DeletionOutcome::trashed:
            ++originals_trashed;
            return;
        case DeletionOutcome::deleted:
            ++originals_deleted;
            return;
        default:
            ++originals_kept;
            rows.push_back({fr(file.source_path),
                            fr("copiée, mais l'original est ")
                                + kept_text(*file.source_deletion, file.deletion_error)});
        }
    };
    for (const auto& file : report.files) {
        if (file.succeeded())
            ++arrived;
        else if (file.media.outcome != CopyResult::Outcome::copied)
            rows.push_back({fr(file.media.source_path), copy_text(file.media)});
        for (const auto& companion : file.companions)
            if (companion.outcome != CopyResult::Outcome::copied)
                rows.push_back({fr(companion.source_path), fr("accompagnant : ") + copy_text(companion)});
        original(file.media);
        for (const auto& companion : file.companions)
            original(companion);
    }
    // Converti à la volée, un fichier n'a pas la taille que l'iPhone annonçait,
    // et la copie le croit changé depuis l'analyse.
    const auto changed = [](const CopiedFile& file) { return file.outcome == CopyResult::Outcome::changed; };
    const bool conversion_suspected =
        source.may_convert_photos()
        && std::ranges::any_of(report.files, changed, &FileTransfer::media);
    const auto failed = report.failures().size();
    const auto not_reached = plan.operations.size() - std::min(plan.operations.size(), report.files.size());

    // Le ménage des doublons, fait avant le transfert.
    std::size_t cleaned = 0;
    for (const auto& entry : report.cleanup.entries) {
        const auto& item = media_of(analysis, entry.media);
        const auto path = fr(entry.companion ? item.companions.at(*entry.companion).entry.relative_path
                                             : item.entry.relative_path);
        switch (entry.outcome) {
        case CleanupEntry::Outcome::removed:
            if (entry.deletion == DeletionOutcome::trashed || entry.deletion == DeletionOutcome::deleted)
                ++cleaned;
            else
                rows.push_back({path, fr("ménage : doublon ") + kept_text(entry.deletion, entry.error)});
            break;
        case CleanupEntry::Outcome::not_identical:
            rows.push_back({path, fr("ménage : gardé, il n'est pas identique octet par octet à la copie qui reste")});
            break;
        case CleanupEntry::Outcome::unreadable:
            rows.push_back({path, with_error(fr("ménage : gardé, la comparaison n'a pas pu se faire"), entry.error)});
            break;
        case CleanupEntry::Outcome::carrier_kept:
            break;
        }
    }

    // Les écartées des séries, mises à la corbeille après le transfert.
    std::size_t set_aside_removed = 0;
    for (const auto& entry : report.set_aside) {
        const auto& item = analysis.source.media.at(entry.media_index);
        const auto path = fr(entry.companion ? item.companions.at(*entry.companion).entry.relative_path
                                             : item.entry.relative_path);
        switch (entry.outcome) {
        case SetAsideEntry::Outcome::removed:
            if (entry.deletion == DeletionOutcome::trashed || entry.deletion == DeletionOutcome::deleted)
                set_aside_removed += entry.companion ? 0 : 1;
            else
                rows.push_back({path, fr("écartée de sa série, ") + kept_text(entry.deletion, entry.error)});
            break;
        case SetAsideEntry::Outcome::series_unsafe: {
            // Une série toute décochée garde ses photos, comme on l'a voulu.
            const auto trim = std::ranges::find(plan.series, entry.series, &SeriesTrim::number);
            if (trim == plan.series.end() || trim->kept.empty())
                break;
            wxString what;
            what << fr("écartée de la série ") << entry.series
                 << fr(", gardée : aucune photo gardée de cette série n'est arrivée");
            rows.push_back({path, what});
            break;
        }
        case SetAsideEntry::Outcome::carrier_kept:
            break;
        }
    }

    wxString heading;
    switch (report.outcome) {
    case ScanOutcome::completed:
        heading = failed == 0 && rows.empty() ? fr("Transfert terminé, sans erreur.") : fr("Transfert terminé.");
        break;
    case ScanOutcome::interrupted:
        heading = fr("Transfert arrêté. Pour finir, analyser et transférer de nouveau : ce qui est arrivé sera "
                     "reconnu.");
        break;
    case ScanOutcome::source_unavailable:
        heading = fr("Transfert interrompu : la source n'est plus là. Pour finir, la rebrancher, puis analyser et "
                     "transférer de nouveau : ce qui est arrivé sera reconnu.");
        break;
    }

    wxString summary;
    summary << fr("Arrivées : ") << arrived << fr(" sur ") << plan.operations.size()
            << fr(" photos et vidéos, avec leurs accompagnants.") << "\n";
    if (failed > 0)
        summary << fr("En échec : ") << failed
                << (failed == 1 ? fr(", sa source est intacte.") : fr(", leur source est intacte.")) << "\n";
    if (conversion_suspected)
        summary << fr("Des photos n'ont pas la taille annoncée. ") << conversion_text(fr(source.display_name()))
                << "\n" << keep_originals_text() << "\n";
    if (not_reached > 0)
        summary << fr("Pas atteintes, restées sur la source : ") << not_reached << "\n";
    if (moving)
        summary << fr("Originaux retirés de la source : ") << originals_trashed << fr(" à la corbeille, ")
                << originals_deleted << fr(" définitivement, ") << originals_kept << fr(" gardés.") << "\n";
    if (!report.cleanup.entries.empty())
        summary << fr("Ménage des doublons : ") << cleaned << fr(" supprimés.") << "\n";
    if (const auto set_aside = plan.set_aside_count(); set_aside > 0) {
        summary << fr("Écartées des séries : ") << set_aside;
        if (moving && session.options().trash_set_aside)
            summary << fr(", ") << set_aside_removed << fr(" retirées de la source, ")
                    << set_aside - set_aside_removed << fr(" gardées.");
        else
            summary << fr(", laissées sur la source.");
        summary << "\n";
    }
    if (report.leftovers_removed > 0)
        summary << fr("Restes d'un transfert précédent effacés : ") << report.leftovers_removed << "\n";
    if (run.journal.empty())
        summary << with_error(fr("Le journal n'a pas pu s'écrire."), run.journal_error);
    else
        summary << fr("Journal : ") << from_path(run.journal);

    wxDialog dialog(parent, wxID_ANY, fr("Bilan du transfert"), wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* title = new wxStaticText(&dialog, wxID_ANY, heading);
    title->SetFont(title->GetFont().Bold());
    layout->Add(title, 0, wxALL, 12);
    layout->Add(new wxStaticText(&dialog, wxID_ANY, summary), 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    if (!rows.empty()) {
        layout->Add(new wxStaticText(&dialog, wxID_ANY, fr("À regarder :")), 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
        layout->Add(new RowList(&dialog, std::move(rows)), 1, wxEXPAND | wxLEFT | wxRIGHT, 12);
    }

    auto* footer = new wxBoxSizer(wxHORIZONTAL);
    auto* open_journal = new wxButton(&dialog, wxID_ANY, fr("Ouvrir le journal"));
    open_journal->Enable(!run.journal.empty());
    auto* open_destination = new wxButton(&dialog, wxID_ANY, fr("Ouvrir la destination"));
    footer->Add(open_journal, 0, wxRIGHT, 8);
    footer->Add(open_destination, 0);
    footer->AddStretchSpacer();
    auto* close = new wxButton(&dialog, wxID_OK, fr("Fermer"));
    close->SetDefault();
    footer->Add(close, 0);
    layout->Add(footer, 0, wxEXPAND | wxALL, 12);

    open_journal->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { wxLaunchDefaultApplication(from_path(run.journal)); });
    open_destination->Bind(wxEVT_BUTTON,
                           [&](wxCommandEvent&) { wxLaunchDefaultApplication(from_path(destination_root)); });

    dialog.SetEscapeId(wxID_OK);
    dialog.SetSizerAndFit(layout);
    dialog.SetSize(wxSize(std::max(dialog.GetSize().x, 860), dialog.GetSize().y));
    dialog.CentreOnParent();
    // Entrée ferme : sous GTK, elle active le bouton qui a le focus, pas
    // celui par défaut.
    close->SetFocus();
    dialog.ShowModal();
}

} // namespace transfertphoto::app
