#include "main_frame.hpp"

#include "photo_viewer.hpp"
#include "text.hpp"

#include "core/local_date_time.hpp"
#include "core/media_format.hpp"
#include "core/version.hpp"

#include <wx/arrstr.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dirdlg.h>
#include <wx/gauge.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <utility>

namespace transfertphoto::app {
namespace {

wxString phase_label(AnalysisPhase phase)
{
    switch (phase) {
    case AnalysisPhase::source_scan:
        return fr("Parcours de la source…");
    case AnalysisPhase::source_signatures:
        return fr("Lecture des signatures de la source…");
    case AnalysisPhase::destination_scan:
        return fr("Parcours de la destination…");
    case AnalysisPhase::destination_signatures:
        return fr("Lecture des signatures de la destination…");
    case AnalysisPhase::source_dates:
        return fr("Dates des photos et vidéos de la source…");
    case AnalysisPhase::destination_dates:
        return fr("Dates des photos et vidéos de la destination…");
    case AnalysisPhase::duplicate_heads:
    case AnalysisPhase::duplicate_wholes:
        return fr("Recherche des doublons…");
    }
    return {};
}

LocalDateTime now()
{
    const auto seconds = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
    return local_from_unix_seconds(seconds.count());
}

} // namespace

wxString human_bytes(std::uint64_t bytes)
{
    constexpr const char* units[] = {"o", "Ko", "Mo", "Go", "To"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    char text[32];
    if (unit == 0)
        std::snprintf(text, sizeof text, "%llu %s", static_cast<unsigned long long>(bytes), units[unit]);
    else
        std::snprintf(text, sizeof text, "%.1f %s", value, units[unit]);
    // Virgule décimale, à la française.
    std::string result(text);
    std::ranges::replace(result, '.', ',');
    return fr(result);
}

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, fr("TransfertPhoto ") + fr(version()), wxDefaultPosition, wxSize(960, 700))
{
    auto* panel = new wxPanel(this);
    auto* layout = new wxBoxSizer(wxVERTICAL);

    // Où prendre, où ranger.
    auto* places = new wxFlexGridSizer(3, wxSize(8, 8));
    places->AddGrowableCol(1);
    source_picker_ = new wxTextCtrl(panel, wxID_ANY);
    destination_picker_ = new wxTextCtrl(panel, wxID_ANY);
    source_button_ = new wxButton(panel, wxID_ANY, fr("Choisir…"));
    destination_button_ = new wxButton(panel, wxID_ANY, fr("Choisir…"));
    places->Add(new wxStaticText(panel, wxID_ANY, fr("Source :")), 0, wxALIGN_CENTER_VERTICAL);
    places->Add(source_picker_, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
    places->Add(source_button_, 0);
    places->Add(new wxStaticText(panel, wxID_ANY, fr("Destination :")), 0, wxALIGN_CENTER_VERTICAL);
    places->Add(destination_picker_, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
    places->Add(destination_button_, 0);
    layout->Add(places, 0, wxEXPAND | wxALL, 12);

    // Comment.
    auto* options = new wxBoxSizer(wxHORIZONTAL);
    copy_ = new wxRadioButton(panel, wxID_ANY, fr("Copier"), wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
    move_ = new wxRadioButton(panel, wxID_ANY, fr("Déplacer"));
    sort_by_date_ = new wxCheckBox(panel, wxID_ANY, fr("Classer par date (AAAA/MM/JJ)"));
    verify_ = new wxCheckBox(panel, wxID_ANY, fr("Relire chaque copie"));
    options->Add(copy_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    options->Add(move_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 24);
    options->Add(sort_by_date_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 24);
    options->Add(verify_, 0, wxALIGN_CENTER_VERTICAL);
    layout->Add(options, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

    // L'analyse.
    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    analyse_ = new wxButton(panel, wxID_ANY, fr("Analyser"));
    stop_ = new wxButton(panel, wxID_ANY, fr("Arrêter"));
    gauge_ = new wxGauge(panel, wxID_ANY, 1000);
    actions->Add(analyse_, 0, wxRIGHT, 8);
    actions->Add(stop_, 0, wxRIGHT, 12);
    actions->Add(gauge_, 1, wxALIGN_CENTER_VERTICAL);
    layout->Add(actions, 0, wxEXPAND | wxLEFT | wxRIGHT, 12);
    phase_ = new wxStaticText(panel, wxID_ANY, {});
    layout->Add(phase_, 0, wxEXPAND | wxALL, 12);

    summary_ = new wxStaticText(panel, wxID_ANY, fr("Choisissez une source et une destination, puis Analyser."));
    layout->Add(summary_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    // La sélection : ce qui sera transféré.
    auto* choice = new wxBoxSizer(wxHORIZONTAL);
    select_all_ = new wxButton(panel, wxID_ANY, fr("Tout sélectionner"));
    select_none_ = new wxButton(panel, wxID_ANY, fr("Ne rien sélectionner"));
    selection_ = new wxStaticText(panel, wxID_ANY, {});
    choice->Add(select_all_, 0, wxRIGHT, 8);
    choice->Add(select_none_, 0, wxRIGHT, 12);
    choice->Add(selection_, 1, wxALIGN_CENTER_VERTICAL);
    layout->Add(choice, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    grid_ = new ThumbnailGrid(panel);
    layout->Add(grid_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    panel->SetSizer(layout);

    copy_->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) { update_options(); });
    move_->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) { update_options(); });
    source_button_->Bind(wxEVT_BUTTON,
                         [this](wxCommandEvent&) { choose_folder(source_picker_, fr("Choisir la source")); });
    destination_button_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choose_folder(destination_picker_, fr("Choisir la destination"));
    });
    analyse_->Bind(wxEVT_BUTTON, &MainFrame::on_analyse, this);
    stop_->Bind(wxEVT_BUTTON, &MainFrame::on_stop, this);
    select_all_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { grid_->select_all(true); });
    select_none_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { grid_->select_all(false); });
    grid_->on_selection_changed = [this] { on_selection_changed(); };
    grid_->on_open = [this](std::size_t index) { open_viewer(index); };
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::on_close, this);

    apply(load_settings(settings_file()));
    set_running(false);
}

MainFrame::~MainFrame()
{
    stop_worker();
}

Settings MainFrame::settings() const
{
    Settings settings;
    settings.source = utf8(source_picker_->GetValue());
    settings.destination = utf8(destination_picker_->GetValue());
    settings.mode = move_->GetValue() ? TransferMode::move : TransferMode::copy;
    settings.sort_by_date = sort_by_date_->GetValue();
    settings.verify_copies = copy_->GetValue() && verify_->GetValue();
    return settings;
}

void MainFrame::apply(const Settings& settings)
{
    source_picker_->SetValue(wxString::FromUTF8(settings.source));
    destination_picker_->SetValue(wxString::FromUTF8(settings.destination));
    move_->SetValue(settings.mode == TransferMode::move);
    copy_->SetValue(settings.mode == TransferMode::copy);
    sort_by_date_->SetValue(settings.sort_by_date);
    verify_->SetValue(settings.verify_copies);
    update_options();
}

void MainFrame::update_options()
{
    // En déplacement, la copie est toujours relue : la case le montre.
    if (move_->GetValue()) {
        verify_->SetValue(true);
        verify_->Disable();
    } else {
        verify_->Enable(worker_.joinable() ? false : true);
    }
}

void MainFrame::set_running(bool running)
{
    analyse_->Enable(!running);
    stop_->Enable(running);
    source_picker_->Enable(!running);
    destination_picker_->Enable(!running);
    source_button_->Enable(!running);
    destination_button_->Enable(!running);
    copy_->Enable(!running);
    move_->Enable(!running);
    sort_by_date_->Enable(!running);
    select_all_->Enable(!running && session_);
    select_none_->Enable(!running && session_);
    if (running)
        verify_->Disable();
    else
        update_options();
    if (!running)
        gauge_->SetValue(0);
}

void MainFrame::on_analyse(wxCommandEvent&)
{
    const auto source_path = to_path(source_picker_->GetValue());
    const auto destination_path = to_path(destination_picker_->GetValue());
    if (source_path.empty() || destination_path.empty()) {
        wxMessageBox(fr("Choisissez une source et une destination."), fr("TransfertPhoto"), wxOK | wxICON_INFORMATION,
                     this);
        return;
    }
    std::error_code error;
    if (std::filesystem::equivalent(source_path, destination_path, error)) {
        wxMessageBox(fr("La source et la destination sont le même dossier."), fr("TransfertPhoto"),
                     wxOK | wxICON_WARNING, this);
        return;
    }

    (void)save_settings(settings_file(), settings());
    thumbnails_.reset();
    grid_->set_items({});
    session_.reset();
    source_ = std::make_unique<DirectorySource>(source_path);
    destination_ = std::make_unique<DirectorySource>(destination_path);
    summary_->SetLabel({});
    selection_->SetLabel({});
    set_running(true);

    worker_ = std::jthread([this, destination_path, started = now()](std::stop_token stop) {
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        std::optional<AnalysisPhase> last_phase;
        auto analysis = analyse(*source_, *destination_, destination_path, started, stop,
                                [&](const AnalysisProgress& progress) {
                                    // Une dizaine de mises à jour par seconde suffit à l'œil.
                                    const auto time = std::chrono::steady_clock::now();
                                    if (last_phase == progress.phase && time - last < std::chrono::milliseconds(100))
                                        return;
                                    last = time;
                                    last_phase = progress.phase;
                                    CallAfter([this, progress] { show_progress(progress); });
                                });
        auto shared = std::make_shared<Analysis>(std::move(analysis));
        CallAfter([this, shared] { show_analysis(std::move(*shared)); });
    });
}

void MainFrame::choose_folder(wxTextCtrl* field, const wxString& title)
{
    wxDirDialog dialog(this, title, field->GetValue(), wxDD_DEFAULT_STYLE);
    if (dialog.ShowModal() == wxID_OK)
        field->SetValue(dialog.GetPath());
}

void MainFrame::on_stop(wxCommandEvent&)
{
    worker_.request_stop();
    phase_->SetLabel(fr("Arrêt demandé…"));
}

void MainFrame::stop_worker()
{
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void MainFrame::on_close(wxCloseEvent&)
{
    stop_worker();
    thumbnails_.reset();
    (void)save_settings(settings_file(), settings());
    Destroy();
}

void MainFrame::show_progress(const AnalysisProgress& progress)
{
    if (!worker_.joinable())
        return;
    phase_->SetLabel(phase_label(progress.phase));
    if (progress.total == 0)
        gauge_->Pulse();
    else
        gauge_->SetValue(static_cast<int>(std::min<std::uint64_t>(1000, progress.done * 1000 / progress.total)));
}

void MainFrame::show_analysis(Analysis analysis)
{
    if (worker_.joinable())
        worker_.join();
    set_running(false);

    switch (analysis.outcome) {
    case ScanOutcome::interrupted:
        phase_->SetLabel(fr("Analyse arrêtée."));
        return;
    case ScanOutcome::source_unavailable:
        phase_->SetLabel(analysis.destination_lost ? fr("La destination a disparu pendant l'analyse.")
                                                   : fr("La source n'est pas disponible."));
        return;
    case ScanOutcome::completed:
        break;
    }

    std::size_t photos = 0;
    std::size_t videos = 0;
    std::size_t companions = 0;
    for (const auto& item : analysis.source.media) {
        (kind_of(item.format) == MediaKind::photo ? photos : videos) += 1;
        companions += item.companions.size();
    }
    const auto implausible =
        std::ranges::count_if(analysis.verdicts, [](const DateVerdict& verdict) { return !verdict.plausible(); });

    wxString text;
    text << fr("Photos : ") << photos << fr(" · vidéos : ") << videos << fr(" · accompagnants : ") << companions
         << "\n";
    text << fr("Groupes de doublons : ") << analysis.duplicates.groups.size() << fr(" · dates invraisemblables : ")
         << static_cast<long>(implausible) << "\n";
    text << fr("Laissés sur place — fichiers ignorés : ") << analysis.source.ignored.size() << fr(" · exclus : ")
         << analysis.source.excluded.size() << fr(" · accompagnants orphelins : ")
         << analysis.source.orphan_companions.size() << "\n";
    text << fr("Anomalies : ") << analysis.source.anomaly_count() << "\n";
    if (analysis.free_space)
        text << fr("Espace libre en destination : ") << human_bytes(*analysis.free_space) << "\n";
    summary_->SetLabel(text);
    phase_->SetLabel(fr("Analyse terminée."));

    session_ = std::make_unique<TransferSession>(std::move(analysis));
    session_->options().mode = move_->GetValue() ? TransferMode::move : TransferMode::copy;
    session_->options().sort_by_date = sort_by_date_->GetValue();
    session_->options().verify_copies = verify_->GetValue();
    set_running(false);
    show_grid();
    // Le bilan a grandi : le panneau se remet en page.
    summary_->GetParent()->Layout();
}

void MainFrame::show_grid()
{
    const auto& analysis = session_->analysis();

    // Les copies identiques de chaque photo de la source : combien dans la
    // source, et si la destination en a une.
    struct Copies {
        std::size_t in_source = 0;
        bool in_destination = false;
    };
    std::vector<Copies> copies(analysis.source.media.size());
    for (const auto& group : analysis.duplicates.groups) {
        Copies count;
        for (const auto& member : group.members) {
            if (member.side == Side::source)
                ++count.in_source;
            else
                count.in_destination = true;
        }
        for (const auto& member : group.members)
            if (member.side == Side::source && member.index < copies.size())
                copies[member.index] = count;
    }

    std::vector<GridItem> items;
    items.reserve(analysis.source.media.size());
    for (std::size_t i = 0; i < analysis.source.media.size(); ++i) {
        const auto& item = analysis.source.media[i];
        const auto& path = item.entry.relative_path;
        GridItem cell;
        cell.name = fr(std::string_view(path).substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1));
        const auto dot = path.rfind('.');
        cell.kind = fr(dot == std::string::npos ? std::string() : path.substr(dot + 1)).Upper();
        const auto& retained = analysis.source_dating.media[i].retained();
        char date[32];
        std::snprintf(date, sizeof date, "%02u/%02u/%04d %02u:%02u", retained.value.day, retained.value.month,
                      retained.value.year, retained.value.hour, retained.value.minute);
        const char* origin = retained.origin == DateOrigin::metadata    ? "métadonnées"
                             : retained.origin == DateOrigin::file_name ? "nom"
                                                                        : "modification";
        cell.date = fr(retained.has_time ? date : std::string(date).substr(0, 10));
        cell.origin = fr("date : ") + fr(origin);

        // Ce qu'elle a d'anormal, en marques sur la vignette et en infobulle.
        wxArrayString remarks;
        switch (item.signature.verdict) {
        case SignatureVerdict::matches:
            break;
        case SignatureVerdict::mismatch:
            cell.suspicious_content = true;
            remarks.Add(fr("! Le contenu ne correspond pas à l'extension"));
            break;
        case SignatureVerdict::unreadable:
            cell.suspicious_content = true;
            remarks.Add(fr("! Le début du fichier n'a pas pu être lu"));
            break;
        }
        if (const auto& verdict = analysis.verdicts[i]; !verdict.plausible()) {
            cell.doubtful_date = true;
            const auto reasons = verdict.reasons;
            const char* why = (reasons & ImplausibleReason::future)         ? "dans le futur"
                              : (reasons & ImplausibleReason::null_date)    ? "nulle"
                              : (reasons & ImplausibleReason::known_origin) ? "remise à zéro (horloge non réglée)"
                                                                            : "bien antérieure au reste";
            remarks.Add(fr("? Date invraisemblable : ") + fr(why));
        }
        if (const auto& count = copies[i]; count.in_source > 1 || count.in_destination) {
            cell.duplicate = true;
            if (count.in_destination)
                remarks.Add(fr("= Déjà dans la destination"));
            if (count.in_source == 2)
                remarks.Add(fr("= Une autre copie identique dans la source"));
            else if (count.in_source > 2)
                remarks.Add(fr("= ") << (count.in_source - 1) << fr(" autres copies identiques dans la source"));
        }
        cell.remarks = wxJoin(remarks, '\n', 0);
        items.push_back(std::move(cell));
    }
    grid_->set_items(std::move(items));
    on_selection_changed();

    grid_->SetFocus();
    thumbnails_ = std::make_unique<ThumbnailLoader>(
        *source_, analysis.source, [this](std::size_t index, std::vector<std::uint8_t> jpeg) {
            CallAfter([this, index, jpeg = std::move(jpeg)]() mutable { grid_->set_thumbnail(index, std::move(jpeg)); });
        });
}

void MainFrame::on_selection_changed()
{
    if (!session_)
        return;
    session_->set_selection(grid_->selection());
    const auto chosen = grid_->selected_count();
    const auto total = grid_->size();
    wxString text;
    if (chosen == 0)
        text = fr("Rien de sélectionné : rien ne sera transféré.");
    else if (chosen == total)
        text << fr("Toutes sélectionnées (") << total << fr(") : elles seront transférées.");
    else if (chosen == 1)
        text << fr("1 sur ") << total << fr(" sélectionnée : seule elle sera transférée, les autres restent sur la source.");
    else
        text << chosen << fr(" sur ") << total
             << fr(" sélectionnées : seules elles seront transférées, les autres restent sur la source.");
    selection_->SetLabel(text);
}

void MainFrame::open_viewer(std::size_t index)
{
    if (!session_ || !source_ || index >= session_->analysis().source.media.size())
        return;
    const auto& item = session_->analysis().source.media[index];
    const auto& cell = grid_->item(index);
    PhotoViewer viewer(this, *source_, item,
                       fr(item.entry.relative_path) + fr(" — ") + cell.date + " (" + cell.origin + ")");
    viewer.ShowModal();
}

} // namespace transfertphoto::app
