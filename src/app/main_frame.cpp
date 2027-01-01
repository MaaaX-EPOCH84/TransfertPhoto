#include "main_frame.hpp"

#include "labels.hpp"
#include "photo_viewer.hpp"
#include "recap_dialog.hpp"
#include "result_dialog.hpp"
#include "series_dialog.hpp"
#include "text.hpp"

#include "core/local_date_time.hpp"
#include "core/deleter.hpp"
#include "core/journal.hpp"
#include "core/media_format.hpp"
#include "core/patient_source.hpp"
#include "core/series.hpp"
#include "core/version.hpp"

#include <wx/arrstr.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dirdlg.h>
#include <wx/gauge.h>
#include <wx/menu.h>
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
    options->Add(verify_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 24);
    // Les crans dans l'ordre de SeriesStrictness.
    const wxString strictness_labels[] = {fr("stricte"), fr("normale"), fr("large")};
    series_strictness_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                      static_cast<int>(std::size(strictness_labels)), strictness_labels);
    series_strictness_->SetToolTip(fr("Ressemblance demandée entre deux photos qui se suivent pour en faire une série :\n"
                                      "stricte, presque identiques ; large, simplement proches."));
    options->Add(new wxStaticText(panel, wxID_ANY, fr("Séries :")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    options->Add(series_strictness_, 0, wxALIGN_CENTER_VERTICAL);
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
    notice_ = new wxStaticText(panel, wxID_ANY, {});
    notice_->SetFont(notice_->GetFont().Bold());
    notice_->Hide();
    layout->Add(notice_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    // La sélection : ce qui sera transféré.
    auto* choice = new wxBoxSizer(wxHORIZONTAL);
    select_all_ = new wxButton(panel, wxID_ANY, fr("Tout sélectionner"));
    select_none_ = new wxButton(panel, wxID_ANY, fr("Ne rien sélectionner"));
    // Coupé au besoin, le texte entier en infobulle : la ligne garde ses boutons.
    selection_ = new wxStaticText(panel, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize,
                                  wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    choice->Add(select_all_, 0, wxRIGHT, 8);
    choice->Add(select_none_, 0, wxRIGHT, 12);
    choice->Add(selection_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    // Les séries se regardent quand on veut : aucune question n'est posée
    // d'office, et le transfert ne les attend pas.
    series_button_ = new wxButton(panel, wxID_ANY, fr("Séries (0)…"));
    series_button_->SetToolTip(fr("Les photos qui se suivent et se ressemblent (rafales, séries) : "
                                  "les voir une série à la fois, et choisir celles à garder."));
    choice->Add(series_button_, 0, wxRIGHT, 8);
    // Les questions d'abord, puis le récapitulatif.
    transfer_ = new wxButton(panel, wxID_ANY, fr("Transférer…"));
    choice->Add(transfer_, 0);
    layout->Add(choice, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    grid_ = new ThumbnailGrid(panel);
    layout->Add(grid_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

    panel->SetSizer(layout);

    copy_->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) { update_options(); });
    move_->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) { update_options(); });
    sort_by_date_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { sync_options(); });
    verify_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { sync_options(); });
    // Le cran ne touche pas à l'analyse : les séries se refont aussitôt,
    // sans attendre la prochaine empreinte.
    series_strictness_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        series_timer_.Stop();
        refresh_series();
    });
    transfer_->Bind(wxEVT_BUTTON, &MainFrame::on_transfer, this);
    series_button_->Bind(wxEVT_BUTTON, &MainFrame::on_series, this);
    source_button_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { choose_source(); });
    destination_button_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choose_folder(destination_picker_, fr("Choisir la destination"), destination_picker_->GetValue());
    });
    analyse_->Bind(wxEVT_BUTTON, &MainFrame::on_analyse, this);
    stop_->Bind(wxEVT_BUTTON, &MainFrame::on_stop, this);
    select_all_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { grid_->select_all(true); });
    select_none_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { grid_->select_all(false); });
    grid_->on_selection_changed = [this] { on_selection_changed(); };
    grid_->on_open = [this](std::size_t index) { open_viewer(this, index); };
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::on_close, this);
    series_timer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { refresh_series(); }, series_timer_.GetId());
    device_timer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { watch_device(); }, device_timer_.GetId());

    apply(load_settings(settings_file()));
    set_running(false);
    watch_device();
    if (devices_)
        device_timer_.Start(1000);
}

MainFrame::~MainFrame()
{
    series_timer_.Stop();
    device_timer_.Stop();
    stop_worker();
}

Settings MainFrame::settings() const
{
    Settings settings;
    settings.source = utf8(source_device_ ? source_folder_ : source_picker_->GetValue());
    settings.source_device = source_device_;
    settings.destination = utf8(destination_picker_->GetValue());
    settings.mode = move_->GetValue() ? TransferMode::move : TransferMode::copy;
    settings.sort_by_date = sort_by_date_->GetValue();
    settings.verify_copies = copy_->GetValue() && verify_->GetValue();
    settings.series = series_strictness();
    return settings;
}

void MainFrame::apply(const Settings& settings)
{
    use_source_folder(wxString::FromUTF8(settings.source));
    if (devices_ && settings.source_device)
        use_source_device(*settings.source_device);
    destination_picker_->SetValue(wxString::FromUTF8(settings.destination));
    move_->SetValue(settings.mode == TransferMode::move);
    copy_->SetValue(settings.mode == TransferMode::copy);
    sort_by_date_->SetValue(settings.sort_by_date);
    verify_->SetValue(settings.verify_copies);
    series_strictness_->SetSelection(static_cast<int>(settings.series));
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
    sync_options();
}

void MainFrame::sync_options()
{
    // Les options se changent encore après l'analyse : les choix offerts
    // devant un doublon en dépendent.
    if (!session_)
        return;
    auto& options = session_->options();
    options.mode = move_->GetValue() ? TransferMode::move : TransferMode::copy;
    options.sort_by_date = sort_by_date_->GetValue();
    options.verify_copies = verify_->GetValue();
}

void MainFrame::set_running(bool running)
{
    awaited_by_transfer_.reset();
    analyse_->Enable(!running);
    stop_->Enable(running);
    source_picker_->Enable(!running);
    destination_picker_->Enable(!running);
    source_button_->Enable(!running);
    destination_button_->Enable(!running);
    copy_->Enable(!running);
    move_->Enable(!running);
    sort_by_date_->Enable(!running);
    // Après un transfert, l'analyse ne dit plus ce qu'il y a sur le disque :
    // il faut la refaire avant un autre.
    const bool choosing = !running && session_ && !transferred_;
    select_all_->Enable(choosing);
    select_none_->Enable(choosing);
    transfer_->Enable(choosing);
    series_button_->Enable(choosing && !series_.empty());
    grid_->Enable(!running && !transferred_);
    if (running)
        verify_->Disable();
    else
        update_options();
    if (!running)
        gauge_->SetValue(0);
    set_stop_label(fr("Arrêter"));
}

void MainFrame::set_stop_label(const wxString& label)
{
    if (stop_->GetLabel() == label)
        return;
    stop_->SetLabel(label);
    stop_->GetParent()->Layout();
}

void MainFrame::on_analyse(wxCommandEvent&)
{
    const auto source_path = source_device_ ? std::filesystem::path() : to_path(source_picker_->GetValue());
    const auto destination_path = to_path(destination_picker_->GetValue());
    if ((source_path.empty() && !source_device_) || destination_path.empty()) {
        wxMessageBox(fr("Choisissez une source et une destination."), fr("TransfertPhoto"), wxOK | wxICON_INFORMATION,
                     this);
        return;
    }
    std::error_code error;
    if (!source_device_ && std::filesystem::equivalent(source_path, destination_path, error)) {
        wxMessageBox(fr("La source et la destination sont le même dossier."), fr("TransfertPhoto"),
                     wxOK | wxICON_WARNING, this);
        return;
    }

    (void)save_settings(settings_file(), settings());
    thumbnails_.reset();
    forget_series();
    grid_->set_items({});
    session_.reset();
    if (source_device_)
        source_ = devices_->open(*source_device_);
    else
        source_ = std::make_unique<DirectorySource>(source_path);
    source_name_ = utf8(source_picker_->GetValue());
    source_is_device_ = source_device_.has_value();
    destination_ = std::make_unique<DirectorySource>(destination_path);
    destination_root_ = destination_path;
    summary_->SetLabel({});
    notice_->Hide();
    selection_->SetLabel({});
    transferred_ = false;
    set_running(true);

    worker_ = std::jthread([this, destination_path, from_device = source_is_device_,
                            started = now()](std::stop_token stop) {
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        std::optional<AnalysisPhase> last_phase;
        // Un appareil absent ou débranché s'attend ; un dossier, non.
        std::optional<PatientSource> patient;
        Source& source = from_device ? patient.emplace(*source_, stop, [this](bool waiting) {
            CallAfter([this, waiting] { show_waiting(waiting, false); });
        })
                                     : *source_;
        auto analysis = analyse(source, *destination_, destination_path, started, stop,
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

bool MainFrame::choose_folder(wxTextCtrl* field, const wxString& title, const wxString& start)
{
    wxDirDialog dialog(this, title, start, wxDD_DEFAULT_STYLE);
    if (dialog.ShowModal() != wxID_OK)
        return false;
    field->SetValue(dialog.GetPath());
    return true;
}

void MainFrame::choose_source()
{
    const auto choose_source_folder = [this] {
        const auto start = source_device_ ? source_folder_ : source_picker_->GetValue();
        if (choose_folder(source_picker_, fr("Choisir la source"), start))
            use_source_folder(source_picker_->GetValue());
    };
    if (!devices_) {
        choose_source_folder();
        return;
    }

    // Les appareils se relisent à chaque ouverture : un téléphone branché
    // entre-temps y est.
    const auto devices = devices_->connected();
    constexpr int folder_id = wxID_HIGHEST + 1;
    constexpr int first_device_id = folder_id + 1;
    wxMenu menu;
    menu.Append(folder_id, fr("Un dossier…"));
    menu.AppendSeparator();
    if (devices.empty())
        menu.Append(wxID_ANY, fr("Aucun téléphone ni appareil photo branché"))->Enable(false);
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const int id = first_device_id + static_cast<int>(i);
        menu.AppendCheckItem(id, wxControl::EscapeMnemonics(fr(devices[i].name)));
        menu.Check(id, source_device_ && source_device_->id == devices[i].id);
    }
    const auto below = source_button_->GetPosition() + wxPoint(0, source_button_->GetSize().GetHeight());
    const int chosen = source_button_->GetParent()->GetPopupMenuSelectionFromUser(menu, below);
    if (chosen == folder_id)
        choose_source_folder();
    else if (chosen >= first_device_id)
        use_source_device(devices.at(static_cast<std::size_t>(chosen - first_device_id)));
}

void MainFrame::use_source_folder(const wxString& folder)
{
    source_device_.reset();
    forget_device_message();
    source_folder_ = folder;
    source_picker_->SetValue(folder);
    source_picker_->SetEditable(true);
    source_picker_->UnsetToolTip();
}

void MainFrame::use_source_device(const DeviceInfo& device)
{
    if (!source_device_)
        source_folder_ = source_picker_->GetValue();
    source_device_ = device;
    forget_device_message();
    source_picker_->SetValue(fr(device.name));
    source_picker_->SetEditable(false);
    source_picker_->SetToolTip(fr("Téléphone ou appareil photo. Pour revenir à un dossier : Choisir…"));
}

// Le travail en cours s'est arrêté sur un appareil absent, ou le retrouve.
void MainFrame::show_waiting(bool waiting, bool transferring)
{
    awaited_by_transfer_.reset();
    if (!worker_.joinable())
        return;
    if (waiting) {
        awaited_by_transfer_ = transferring;
        say_what_is_awaited();
        set_stop_label(fr("Abandonner"));
    } else {
        phase_->SetLabel(fr("« ") + fr(source_name_) + fr(" » est là : reprise…"));
        set_stop_label(fr("Arrêter"));
    }
}

// Le branchement, ou la fin de la liste des photos, que macOS dresse avant de
// rien montrer : quelques minutes pour un gros téléphone. Redit à chaque tour,
// l'un suivant l'autre.
void MainFrame::say_what_is_awaited()
{
    const auto name = fr("« ") + fr(source_name_) + fr(" »");
    const auto label =
        source_->is_preparing()
            ? name + fr(" prépare la liste de ses photos. Cela peut prendre quelques minutes.")
            : fr("En attente de ") + name + fr(" : branchez-le et déverrouillez-le. ")
                  + (*awaited_by_transfer_ ? fr("Le transfert") : fr("L'analyse")) + fr(" continuera dès qu'il sera là.");
    if (phase_->GetLabel() != label)
        phase_->SetLabel(label);
}

// Passe par la liste des appareils, qui ne leur demande rien : dans le fil de la
// fenêtre, un appareil lent à répondre la figerait.
bool MainFrame::device_connected()
{
    const auto connected = devices_->connected();
    // Un iPhone monté deux fois n'y est que sous une de ses deux identités.
    return std::ranges::find(connected, source_device_->id, &DeviceInfo::id) != connected.end()
           || devices_->open(*source_device_)->is_available();
}

// Tant que rien n'est analysé, dit si l'appareil choisi manque, et quand il
// arrive.
void MainFrame::watch_device()
{
    if (awaited_by_transfer_ && worker_.joinable() && !worker_.get_stop_token().stop_requested())
        say_what_is_awaited();
    if (!devices_ || !source_device_ || session_ || worker_.joinable())
        return;
    const bool present = device_connected();
    if (present == device_present_)
        return;
    const auto name = fr("« ") + fr(source_device_->name) + fr(" »");
    if (!present)
        phase_->SetLabel(name + fr(" n'est pas branché. Dès qu'il le sera, la fenêtre le dira ; "
                                   "lancée d'ici là, l'analyse l'attendra."));
    else if (device_present_)
        phase_->SetLabel(name + fr(" est branché : Analyser quand vous voulez."));
    device_present_ = present;
}

// La source a changé : ce qui était dit de l'appareil précédent ne vaut plus.
void MainFrame::forget_device_message()
{
    if (device_present_ && !session_)
        phase_->SetLabel({});
    device_present_.reset();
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
    series_timer_.Stop();
    device_timer_.Stop();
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
        if (analysis.destination_lost)
            phase_->SetLabel(fr("La destination a disparu pendant l'analyse."));
        else if (source_is_device_) {
            phase_->SetLabel(fr("Analyse abandonnée : « ") + fr(source_name_)
                             + fr(" » n'est pas accessible. Il doit être branché, déverrouillé, et visible dans "
                                  "le gestionnaire de fichiers."));
            // Ce message reste jusqu'à ce que l'appareil arrive.
            device_present_ = device_connected();
        } else
            phase_->SetLabel(fr("La source n'est pas disponible."));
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
    if (source_->may_convert_photos()) {
        notice_->SetLabel(conversion_text(fr(source_name_)) + "\n" + keep_originals_text());
        notice_->Show();
    }
    phase_->SetLabel(fr("Analyse terminée."));

    session_ = std::make_unique<TransferSession>(std::move(analysis));
    sync_options();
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
        cell.date = date_text(retained);
        cell.origin = fr("date : ") + origin_text(retained.origin);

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
            remarks.Add(fr("? Date invraisemblable : ") + implausible_text(verdict.reasons));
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
    forget_series();
    fingerprints_.assign(analysis.source.media.size(), std::nullopt);
    thumbnails_ = std::make_unique<ThumbnailLoader>(
        *source_, analysis.source, [this](std::size_t index, Thumbnail thumbnail) {
            CallAfter([this, index, thumbnail = std::move(thumbnail)]() mutable {
                take_thumbnail(index, std::move(thumbnail));
            });
        },
        source_is_device_ ? std::function<void(bool)>([this](bool waiting) {
            CallAfter([this, waiting] { show_thumbnails_waiting(waiting); });
        })
                          : std::function<void(bool)>());
}

// Les vignettes attendent elles aussi l'appareil. Ne se dit ni pendant une
// analyse ou un transfert, qui ont leur propre message, ni après un transfert :
// on débranche alors son téléphone, et c'est normal.
void MainFrame::show_thumbnails_waiting(bool waiting)
{
    if (!session_ || transferred_ || worker_.joinable())
        return;
    const auto name = fr("« ") + fr(source_name_) + fr(" »");
    phase_->SetLabel(waiting ? name + fr(" est débranché : les vignettes qui manquent attendent son retour.")
                             : name + fr(" est de retour."));
}

void MainFrame::take_thumbnail(std::size_t index, Thumbnail thumbnail)
{
    // Une vignette d'une analyse précédente peut arriver après la suivante :
    // le rang n'existe plus, ou plus pour la même photo.
    if (index >= fingerprints_.size())
        return;
    if (!thumbnail.jpeg.empty())
        grid_->set_thumbnail(index, std::move(thumbnail.jpeg));
    if (thumbnail.fingerprint) {
        fingerprints_[index] = thumbnail.fingerprint;
        if (!series_timer_.IsRunning())
            series_timer_.StartOnce(500);
    }
}

void MainFrame::refresh_series()
{
    if (!session_)
        return;
    const auto candidates = session_->series_candidates(fingerprints_);
    series_ = find_series(candidates, series_threshold(series_strictness()));
    show_series_marks();
}

void MainFrame::show_series_marks()
{
    std::vector<SeriesMark> marks(grid_->size());
    for (std::size_t number = 0; number < series_.size(); ++number) {
        const SeriesMark mark{number + 1, series_[number].shots.size()};
        for (const auto& shot : series_[number].shots) {
            if (shot.photo < marks.size())
                marks[shot.photo] = mark;
            if (shot.raw && *shot.raw < marks.size())
                marks[*shot.raw] = mark;
        }
    }
    grid_->set_series(std::move(marks));
    wxString label;
    label << fr("Séries (") << series_.size() << fr(")…");
    series_button_->SetLabel(label);
    series_button_->Enable(session_ && !transferred_ && !worker_.joinable() && !series_.empty());
    series_button_->GetParent()->Layout();
}

void MainFrame::on_series(wxCommandEvent&)
{
    if (series_.empty())
        return;
    // Ouverte sur la série de la photo du clavier, sinon sur la première.
    std::size_t first = 0;
    const auto focused = grid_->focused();
    for (std::size_t number = 0; number < series_.size(); ++number)
        for (const auto& shot : series_[number].shots)
            if (shot.photo == focused || shot.raw == focused)
                first = number;
    const auto last = show_series(this, series_, first, *grid_,
                                  [this](wxWindow* parent, std::size_t index) { open_viewer(parent, index); });
    // De retour dans la grille, là où la vue s'est arrêtée.
    if (last < series_.size() && !series_[last].shots.empty())
        grid_->show_item(series_[last].shots.front().photo);
    grid_->SetFocus();
}

SeriesStrictness MainFrame::series_strictness() const
{
    switch (series_strictness_->GetSelection()) {
    case 0:
        return SeriesStrictness::strict;
    case 2:
        return SeriesStrictness::wide;
    default:
        return SeriesStrictness::normal;
    }
}

void MainFrame::forget_series()
{
    series_timer_.Stop();
    fingerprints_.clear();
    series_.clear();
    show_series_marks();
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
    selection_->SetToolTip(text);
}

FileView MainFrame::file_view(FileRef file)
{
    const auto& analysis = session_->analysis();
    const bool from_source = file.side == Side::source;
    const auto& item = (from_source ? analysis.source : analysis.destination).media.at(file.index);
    const auto& dating = (from_source ? analysis.source_dating : analysis.destination_dating).media.at(file.index);
    const auto& path = item.entry.relative_path;

    FileView view;
    view.path = fr(path);
    const auto slash = path.rfind('/');
    view.name = fr(slash == std::string::npos ? path : path.substr(slash + 1));
    const auto dot = path.rfind('.');
    view.kind = fr(dot == std::string::npos ? std::string() : path.substr(dot + 1)).Upper();
    view.date = date_text(dating.retained()) + " (" + origin_text(dating.retained().origin) + ")";
    // La vignette de la grille quand elle est prête ; sinon, et pour la
    // destination, faite sur-le-champ : il n'y a que quelques copies.
    if (from_source)
        view.jpeg = grid_->item(file.index).jpeg;
    if (view.jpeg.empty())
        view.jpeg = make_thumbnail(from_source ? *source_ : *destination_, item);
    return view;
}

void MainFrame::on_transfer(wxCommandEvent&)
{
    if (!session_)
        return;
    sync_options();
    if (grid_->selected_count() == 0) {
        wxMessageBox(fr("Rien n'est sélectionné : il n'y a rien à transférer."), fr("TransfertPhoto"),
                     wxOK | wxICON_INFORMATION, this);
        return;
    }

    // Une question par dialogue, les doublons avant les dates. Chaque réponse
    // peut en régler d'autres (« appliquer à tous ») : le plan se refait
    // après chacune.
    for (;;) {
        const auto plan = session_->plan();
        const auto remaining = plan.pending_duplicates.size() + plan.pending_dates.size();
        if (remaining == 0)
            break;
        const bool answered =
            !plan.pending_duplicates.empty()
                ? ask_duplicate(this, *session_, plan.pending_duplicates.front(),
                                [this](FileRef file) { return file_view(file); }, remaining - 1)
                : ask_date(this, *session_, plan.pending_dates.front(),
                           file_view({Side::source, plan.pending_dates.front()}), remaining - 1);
        // Une réponse sur une date peut déplacer une photo dans l'ordre de
        // prise de vue, donc dans ses séries.
        if (answered && plan.pending_duplicates.empty())
            refresh_series();
        if (!answered) {
            phase_->SetLabel(fr("Questions interrompues : Transférer… reprendra là, les réponses données restent."));
            return;
        }
    }
    phase_->SetLabel(fr("Toutes les questions ont une réponse."));

    // L'essai à blanc, puis Lancer. Les séries s'y figent telles que la
    // grille les montre : ce qui en est écarté est ce qui y est décoché.
    session_->set_series(series_);
    const auto plan = session_->plan();
    const auto launch = show_recap(this, *session_, plan, *source_, *destination_);
    if (!launch) {
        phase_->SetLabel(fr("Transfert pas lancé : Transférer… y revient."));
        return;
    }
    session_->options().trash_set_aside = launch->trash_set_aside;
    start_transfer(plan, *launch);
}

void MainFrame::start_transfer(const TransferPlan& plan, const Launch& launch)
{
    sync_options();
    // Le transfert passe avant les vignettes.
    if (thumbnails_)
        thumbnails_->pause(true);
    set_running(true);
    grid_->Enable(false);
    phase_->SetLabel(fr("Transfert en cours…"));
    gauge_->SetValue(0);

    auto shared_plan = std::make_shared<const TransferPlan>(plan);
    worker_ = std::jthread([this, shared_plan, from_device = source_is_device_,
                            confirmed = launch.permanent_deletion_confirmed, source_name = source_name_,
                            started = now()](std::stop_token stop) {
        if (thumbnails_)
            thumbnails_->wait_idle(stop);
        SystemDeleter deleter;
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        // Le téléphone débranché en cours de route s'attend, comme à l'analyse.
        std::optional<PatientSource> patient;
        Source& source = from_device ? patient.emplace(*source_, stop, [this](bool waiting) {
            CallAfter([this, waiting] { show_waiting(waiting, true); });
        })
                                     : *source_;
        auto run = carry_out(*session_, *shared_plan, source, *destination_, destination_root_, source_name, started,
                             journal_directory(), deleter, confirmed, stop, [&](const TransferProgress& progress) {
                                 // Une dizaine de mises à jour par seconde, et toujours la dernière.
                                 const auto time = std::chrono::steady_clock::now();
                                 if (progress.files_done < progress.files_total
                                     && time - last < std::chrono::milliseconds(100))
                                     return;
                                 last = time;
                                 CallAfter([this, progress] { show_transfer_progress(progress); });
                             });
        auto result = std::make_shared<TransferRun>(std::move(run));
        CallAfter([this, shared_plan, result] { show_transfer_result(*shared_plan, *result); });
    });
}

void MainFrame::show_transfer_progress(const TransferProgress& progress)
{
    if (!worker_.joinable())
        return;
    wxString text;
    text << fr("Transfert : ") << progress.files_done << fr(" fichiers sur ") << progress.files_total << fr(" · ")
         << human_bytes(progress.bytes_done) << fr(" sur ") << human_bytes(progress.bytes_total);
    phase_->SetLabel(text);
    if (progress.bytes_total > 0)
        gauge_->SetValue(static_cast<int>(
            std::min(1000.0, 1000.0 * static_cast<double>(progress.bytes_done) / progress.bytes_total)));
}

void MainFrame::show_transfer_result(const TransferPlan& plan, const TransferRun& run)
{
    if (worker_.joinable())
        worker_.join();
    transferred_ = true;
    set_running(false);
    if (thumbnails_)
        thumbnails_->pause(false);
    switch (run.report.outcome) {
    case ScanOutcome::completed:
        phase_->SetLabel(fr("Transfert terminé. Pour un autre, Analyser de nouveau."));
        break;
    case ScanOutcome::interrupted:
        phase_->SetLabel(fr("Transfert arrêté. Pour le finir, Analyser de nouveau."));
        break;
    case ScanOutcome::source_unavailable:
        phase_->SetLabel(source_is_device_ ? fr("Transfert abandonné : « ") + fr(source_name_)
                                                 + fr(" » n'est pas revenu. Pour le finir, Analyser de nouveau.")
                                           : fr("Transfert interrompu : la source a disparu."));
        break;
    }
    show_result(this, *session_, plan, run, *source_, destination_root_);
}

void MainFrame::open_viewer(wxWindow* parent, std::size_t index)
{
    if (!session_ || !source_ || index >= session_->analysis().source.media.size())
        return;
    const auto& item = session_->analysis().source.media[index];
    const auto& cell = grid_->item(index);
    PhotoViewer viewer(parent, *source_, item,
                       fr(item.entry.relative_path) + fr(" — ") + cell.date + " (" + cell.origin + ")");
    viewer.ShowModal();
}

} // namespace transfertphoto::app
