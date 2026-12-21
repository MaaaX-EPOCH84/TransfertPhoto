#pragma once

#include "core/dating.hpp"
#include "core/deleter.hpp"
#include "core/duplicates.hpp"
#include "core/implausible_date.hpp"
#include "core/inventory.hpp"
#include "core/journal.hpp"
#include "core/local_date_time.hpp"
#include "core/series.hpp"
#include "core/source.hpp"
#include "core/transfer.hpp"
#include "core/transfer_plan.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace transfertphoto {

// Les phases de l'analyse, dans l'ordre, pour la barre de progression.
enum class AnalysisPhase {
    source_scan,            // parcours de la source : total inconnu
    source_signatures,      // lecture des signatures
    destination_scan,
    destination_signatures,
    source_dates,
    destination_dates,
    duplicate_heads,        // en octets
    duplicate_wholes,       // en octets
};

struct AnalysisProgress {
    AnalysisPhase phase = AnalysisPhase::source_scan;
    std::uint64_t done = 0;
    std::uint64_t total = 0; // 0 si inconnu
};

// Tout ce que la fenêtre montre après l'analyse.
struct Analysis {
    // Interrompue, ou source perdue ; la destination perdue en cours de route
    // se dit aussi source_unavailable, avec destination_lost.
    ScanOutcome outcome = ScanOutcome::completed;
    bool destination_lost = false;

    Inventory source;
    Inventory destination;
    Dating source_dating;
    Dating destination_dating;
    std::vector<DateVerdict> verdicts; // au rang de la source
    DuplicateSearch duplicates;        // sur toute la source
    std::optional<std::uint64_t> free_space;

    [[nodiscard]] DestinationDate destination_date() const;
};

// Analyse une source et une destination, en arrière-plan : inventaires, dates,
// jugement des dates contre now, doublons. destination_root sert à mesurer
// l'espace libre. Une étape interrompue ou une source perdue arrête là, et
// l'issue le dit.
[[nodiscard]] Analysis analyse(Source& source, Source& destination, const std::filesystem::path& destination_root,
                               const LocalDateTime& now, std::stop_token stop,
                               const std::function<void(const AnalysisProgress&)>& on_progress = {});

// Les doublons, réduits à la sélection : un membre de la source désélectionné
// en sort, et un groupe qui n'a plus deux membres disparaît.
[[nodiscard]] DuplicateSearch restrict_to_selection(const DuplicateSearch& duplicates,
                                                    const std::vector<bool>& selected);

// L'état d'un transfert entre l'analyse et le lancement : la sélection, les
// réponses et les options. Changer la sélection change les groupes de
// doublons ; les réponses propres aux groupes s'effacent alors, « appliquer à
// tous » reste.
class TransferSession {
public:
    explicit TransferSession(Analysis analysis);

    [[nodiscard]] const Analysis& analysis() const { return analysis_; }

    [[nodiscard]] const std::vector<bool>& selection() const { return selected_; }
    void select(std::size_t media_index, bool selected);
    void select_all(bool selected);
    // Toute la sélection d'un coup, telle que la grille la tient : les
    // doublons ne se recalculent qu'une fois, et seulement si elle a changé.
    // Une sélection qui n'a pas un rang par photo ou vidéo est ignorée.
    void set_selection(const std::vector<bool>& selected);

    // Les doublons de la sélection : c'est sur eux que portent les questions.
    [[nodiscard]] const DuplicateSearch& duplicates() const { return duplicates_; }

    DateAnswers& date_answers() { return date_answers_; }
    DuplicateAnswers& duplicate_answers() { return duplicate_answers_; }
    TransferOptions& options() { return options_; }
    [[nodiscard]] const TransferOptions& options() const { return options_; }

    // Les séries que le plan prend pour dire les photos écartées, telles que
    // find_series() les a rendues sur series_candidates() ; figées par la
    // fenêtre au récapitulatif.
    void set_series(std::vector<PhotoSeries> series) { series_ = std::move(series); }

    [[nodiscard]] TransferPlan plan() const;

    // Les photos et vidéos de la source telles que les voit la recherche des
    // séries, avec les empreintes connues (au rang de la source ; une liste
    // plus courte laisse les dernières sans empreinte). La date est celle
    // qui classera le fichier : devant une date invraisemblable, le choix
    // fait, sinon celui qui est présélectionné. Les chemins renvoient à
    // l'analyse : la liste ne survit pas à la session.
    [[nodiscard]] std::vector<SeriesCandidate>
    series_candidates(std::span<const std::optional<std::uint64_t>> fingerprints) const;

private:
    void refresh_duplicates();

    Analysis analysis_;
    std::vector<bool> selected_;
    DuplicateSearch duplicates_;
    DateAnswers date_answers_;
    DuplicateAnswers duplicate_answers_;
    TransferOptions options_;
    std::vector<PhotoSeries> series_;
};

struct TransferRun {
    TransferReport report;
    std::filesystem::path journal; // vide si le journal n'a pas pu s'écrire
    std::error_code journal_error;
};

// Mène le transfert d'un plan prêt, puis écrit son journal dans
// journal_folder (journal_directory() en vrai).
[[nodiscard]] TransferRun carry_out(const TransferSession& session, const TransferPlan& plan, Source& source,
                                    Source& destination, const std::filesystem::path& destination_root,
                                    const std::string& source_name, const LocalDateTime& started,
                                    const std::filesystem::path& journal_folder, Deleter& deleter,
                                    bool permanent_deletion_confirmed, std::stop_token stop,
                                    const std::function<void(const TransferProgress&)>& on_progress = {});

} // namespace transfertphoto
