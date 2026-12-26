#include "core/session.hpp"

#include "core/destination.hpp"
#include "core/destination_path.hpp"
#include "core/device_reading.hpp"

#include <algorithm>
#include <utility>

namespace transfertphoto {

DestinationDate Analysis::destination_date() const
{
    return [this](std::size_t index) -> std::optional<LocalDateTime> {
        if (index >= destination_dating.media.size())
            return std::nullopt;
        return destination_dating.media[index].retained().value;
    };
}

Analysis analyse(Source& original, Source& destination, const std::filesystem::path& destination_root,
                 const LocalDateTime& now, std::stop_token stop,
                 const std::function<void(const AnalysisProgress&)>& on_progress)
{
    // Le début de chaque fichier d'un appareil sert à toute l'analyse.
    HeadCacheSource source(original);
    Analysis analysis;
    const auto report = [&](AnalysisPhase phase, std::uint64_t done, std::uint64_t total) {
        if (on_progress)
            on_progress(AnalysisProgress{phase, done, total});
    };
    const auto inventory_progress = [&](AnalysisPhase scan, AnalysisPhase signatures) {
        return [&report, scan, signatures](const InventoryProgress& progress) {
            report(progress.phase == InventoryProgress::Phase::scanning ? scan : signatures, progress.done,
                   progress.total);
        };
    };
    const auto stopped = [&](ScanOutcome outcome, bool destination_side) {
        Analysis result;
        result.outcome = outcome;
        result.destination_lost = destination_side && outcome == ScanOutcome::source_unavailable;
        return result;
    };

    analysis.source = take_inventory(source, stop,
                                     inventory_progress(AnalysisPhase::source_scan, AnalysisPhase::source_signatures));
    if (analysis.source.outcome != ScanOutcome::completed)
        return stopped(analysis.source.outcome, false);

    analysis.destination = take_destination_inventory(
        destination, stop, inventory_progress(AnalysisPhase::destination_scan, AnalysisPhase::destination_signatures));
    if (analysis.destination.outcome != ScanOutcome::completed)
        return stopped(analysis.destination.outcome, true);

    analysis.source_dating = date_media(source, analysis.source, stop, [&](const DatingProgress& progress) {
        report(AnalysisPhase::source_dates, progress.done, progress.total);
    });
    if (analysis.source_dating.outcome != ScanOutcome::completed)
        return stopped(analysis.source_dating.outcome, false);

    analysis.destination_dating = date_media(destination, analysis.destination, stop,
                                             [&](const DatingProgress& progress) {
                                                 report(AnalysisPhase::destination_dates, progress.done,
                                                        progress.total);
                                             });
    if (analysis.destination_dating.outcome != ScanOutcome::completed)
        return stopped(analysis.destination_dating.outcome, true);

    analysis.verdicts = judge_dates(analysis.source_dating, now);

    analysis.duplicates = find_duplicates(source, analysis.source, destination, analysis.destination, stop,
                                          [&](const DuplicateProgress& progress) {
                                              report(progress.phase == DuplicateProgress::Phase::heads
                                                         ? AnalysisPhase::duplicate_heads
                                                         : AnalysisPhase::duplicate_wholes,
                                                     progress.bytes_done, progress.bytes_total);
                                          });
    if (analysis.duplicates.outcome != ScanOutcome::completed)
        return stopped(analysis.duplicates.outcome, !source.is_available() ? false : !destination.is_available());

    analysis.free_space = free_space_at(destination_root);
    return analysis;
}

DuplicateSearch restrict_to_selection(const DuplicateSearch& duplicates, const std::vector<bool>& selected)
{
    DuplicateSearch restricted;
    restricted.outcome = duplicates.outcome;
    restricted.errors = duplicates.errors;
    for (const auto& group : duplicates.groups) {
        DuplicateGroup kept = group;
        kept.members.clear();
        for (const auto& member : group.members) {
            const bool chosen = member.side == Side::destination || selected.empty()
                                || (member.index < selected.size() && selected[member.index]);
            if (chosen)
                kept.members.push_back(member);
        }
        if (kept.members.size() >= 2)
            restricted.groups.push_back(std::move(kept));
    }
    return restricted;
}

TransferSession::TransferSession(Analysis analysis)
    : analysis_(std::move(analysis)), selected_(analysis_.source.media.size(), true)
{
    refresh_duplicates();
}

void TransferSession::select(std::size_t media_index, bool selected)
{
    if (media_index >= selected_.size() || selected_[media_index] == selected)
        return;
    selected_[media_index] = selected;
    refresh_duplicates();
}

void TransferSession::select_all(bool selected)
{
    selected_.assign(selected_.size(), selected);
    refresh_duplicates();
}

void TransferSession::set_selection(const std::vector<bool>& selected)
{
    if (selected.size() != selected_.size() || selected == selected_)
        return;
    selected_ = selected;
    refresh_duplicates();
}

void TransferSession::refresh_duplicates()
{
    duplicates_ = restrict_to_selection(analysis_.duplicates, selected_);
    // Les groupes ont changé de rang : leurs réponses propres ne valent plus.
    duplicate_answers_.groups.clear();
}

TransferPlan TransferSession::plan() const
{
    return plan_transfer(analysis_.source, analysis_.source_dating, analysis_.verdicts, date_answers_,
                         analysis_.destination, duplicates_, duplicate_answers_, options_,
                         analysis_.destination_date(), analysis_.free_space, selected_, series_);
}

std::vector<SeriesCandidate>
TransferSession::series_candidates(std::span<const std::optional<std::uint64_t>> fingerprints) const
{
    const auto& media = analysis_.source.media;
    // Une analyse interrompue peut ne pas avoir daté ni jugé tout l'inventaire.
    const auto count = std::min({media.size(), analysis_.source_dating.media.size(), analysis_.verdicts.size()});
    std::vector<SeriesCandidate> candidates;
    candidates.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& verdict = analysis_.verdicts[i];
        auto choice = i < date_answers_.media.size() ? date_answers_.media[i] : std::nullopt;
        if (!choice)
            choice = date_answers_.all;
        if (!choice && !verdict.plausible())
            choice = verdict.preselected();
        // Le classement par date ne change rien à la date, seulement au dossier.
        const auto placement = place(analysis_.source_dating.media[i], verdict, choice, true);
        candidates.push_back({media[i].entry.relative_path, media[i].format, placement.date,
                              i < fingerprints.size() ? fingerprints[i] : std::nullopt});
    }
    return candidates;
}

TransferRun carry_out(const TransferSession& session, const TransferPlan& plan, Source& source, Source& destination,
                      const std::filesystem::path& destination_root, const std::string& source_name,
                      const LocalDateTime& started, const std::filesystem::path& journal_folder, Deleter& deleter,
                      bool permanent_deletion_confirmed, std::stop_token stop,
                      const std::function<void(const TransferProgress&)>& on_progress)
{
    const auto& analysis = session.analysis();
    TransferRun run;
    run.report = run_transfer({source, analysis.source, destination, analysis.destination, destination_root, plan,
                               session.options(), deleter, permanent_deletion_confirmed},
                              stop, on_progress);
    const JournalHeader header{started, source_name, destination_root, session.options()};
    run.journal = write_journal(journal_folder, header,
                                journal_text(header, plan, run.report, analysis.source, analysis.destination),
                                run.journal_error);
    return run;
}

} // namespace transfertphoto
