#pragma once

#include "core/device.hpp"
#include "core/directory_source.hpp"
#include "core/session.hpp"
#include "core/settings.hpp"
#include "question_dialogs.hpp"
#include "recap_dialog.hpp"
#include "thumbnail_grid.hpp"
#include "thumbnails.hpp"

#include <wx/frame.h>
#include <wx/timer.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxCloseEvent;
class wxCommandEvent;
class wxGauge;
class wxRadioButton;
class wxStaticText;
class wxTextCtrl;

namespace transfertphoto::app {

// La fenêtre principale : où prendre, où ranger, comment, puis l'analyse.
class MainFrame final : public wxFrame {
public:
    MainFrame();
    ~MainFrame() override;

private:
    void on_analyse(wxCommandEvent& event);
    void on_stop(wxCommandEvent& event);
    void on_close(wxCloseEvent& event);
    void update_options();
    void set_running(bool running);
    void set_stop_label(const wxString& label);
    void show_progress(const AnalysisProgress& progress);
    void show_analysis(Analysis analysis);
    void stop_worker();
    void show_grid();
    void on_selection_changed();
    void open_viewer(wxWindow* parent, std::size_t index);
    void on_series(wxCommandEvent& event);
    void take_thumbnail(std::size_t index, Thumbnail thumbnail);
    void refresh_series();
    void show_series_marks();
    void forget_series();
    [[nodiscard]] SeriesStrictness series_strictness() const;
    void on_transfer(wxCommandEvent& event);
    [[nodiscard]] FileView file_view(FileRef file);
    void sync_options();
    void start_transfer(const TransferPlan& plan, const Launch& launch);
    void show_transfer_progress(const TransferProgress& progress);
    void show_transfer_result(const TransferPlan& plan, const TransferRun& run);
    bool choose_folder(wxTextCtrl* field, const wxString& title, const wxString& start);
    void choose_source();
    void use_source_folder(const wxString& folder);
    void use_source_device(const DeviceInfo& device);
    void show_waiting(bool waiting, bool transferring);
    void say_what_is_awaited();
    void show_thumbnails_waiting(bool waiting);
    [[nodiscard]] bool device_connected();
    void watch_device();
    void forget_device_message();

    [[nodiscard]] Settings settings() const;
    void apply(const Settings& settings);

    // Un champ de dossier : le chemin, et un bouton qui ouvre le dialogue du
    // système. wxDirPickerCtrl afficherait « Browse », wxWidgets n'ayant pas
    // ses traductions ici.
    wxTextCtrl* source_picker_ = nullptr;
    wxTextCtrl* destination_picker_ = nullptr;

    // Les appareils du système, rien là où ils ne sont pas gérés. Quand l'un
    // d'eux est la source, le champ montre son nom et ne se modifie pas ; le
    // dernier dossier choisi reste de côté, pour y revenir.
    std::unique_ptr<DeviceCatalog> devices_ = system_device_catalog();
    std::optional<DeviceInfo> source_device_;
    wxString source_folder_;
    // Avant toute analyse, la fenêtre dit si l'appareil choisi manque, et le
    // voit arriver. Rien tant qu'on n'a pas regardé.
    std::optional<bool> device_present_;
    wxTimer device_timer_;
    // Le travail en cours attend l'appareil ; vrai si c'est un transfert.
    std::optional<bool> awaited_by_transfer_;

    wxButton* source_button_ = nullptr;
    wxButton* destination_button_ = nullptr;
    wxRadioButton* copy_ = nullptr;
    wxRadioButton* move_ = nullptr;
    wxCheckBox* sort_by_date_ = nullptr;
    wxCheckBox* verify_ = nullptr;
    wxChoice* series_strictness_ = nullptr;
    wxButton* analyse_ = nullptr;
    wxButton* stop_ = nullptr;
    wxGauge* gauge_ = nullptr;
    wxStaticText* phase_ = nullptr;
    wxStaticText* summary_ = nullptr;
    // Ce qu'il faut savoir de l'appareil avant de transférer ; caché sinon.
    wxStaticText* notice_ = nullptr;
    wxButton* select_all_ = nullptr;
    wxButton* select_none_ = nullptr;
    wxStaticText* selection_ = nullptr;
    wxButton* series_button_ = nullptr;
    wxButton* transfer_ = nullptr;

    // La source et la destination de la dernière analyse, gardées pour le
    // transfert qui suivra.
    std::unique_ptr<Source> source_;
    // Son nom au journal, et si c'est un appareil, qu'on attend alors quand il
    // manque : le champ peut changer entre l'analyse et le transfert.
    std::string source_name_;
    bool source_is_device_ = false;
    std::unique_ptr<DirectorySource> destination_;
    std::filesystem::path destination_root_;
    // Le transfert de cette analyse est fait : il faut la refaire.
    bool transferred_ = false;
    std::unique_ptr<TransferSession> session_;
    // Après la session, qu'il lit : détruit avant elle.
    std::unique_ptr<ThumbnailLoader> thumbnails_;
    ThumbnailGrid* grid_ = nullptr;

    // Les empreintes visuelles arrivent avec les vignettes, au rang de la
    // source ; les séries se refont au plus deux fois par seconde, pas à
    // chaque empreinte.
    std::vector<std::optional<std::uint64_t>> fingerprints_;
    std::vector<PhotoSeries> series_;
    wxTimer series_timer_;

    // L'analyse se fait dans ce fil, pour que la fenêtre ne se fige jamais.
    std::jthread worker_;
};

} // namespace transfertphoto::app
