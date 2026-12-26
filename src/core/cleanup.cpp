#include "core/cleanup.hpp"

namespace transfertphoto {
namespace {

bool gone(DeletionOutcome outcome)
{
    return outcome == DeletionOutcome::trashed || outcome == DeletionOutcome::deleted;
}

} // namespace

std::vector<FileRef> CleanupReport::removed_media() const
{
    std::vector<FileRef> removed;
    for (const auto& entry : entries) {
        if (!entry.companion && entry.outcome == CleanupEntry::Outcome::removed && gone(entry.deletion))
            removed.push_back(entry.media);
    }
    return removed;
}

CleanupReport clean_duplicates(Source& source, const Inventory& source_inventory, Source& destination,
                               const Inventory& destination_inventory, const DuplicatePlan& plan, Deleter& deleter,
                               bool permanent_deletion_confirmed, std::stop_token stop)
{
    CleanupReport report;
    const auto side_source = [&](Side side) -> Source& { return side == Side::source ? source : destination; };
    const auto item_of = [&](const FileRef& ref) -> const MediaItem& {
        return (ref.side == Side::source ? source_inventory : destination_inventory).media[ref.index];
    };
    const auto entry_of = [&](const FileRef& ref, std::optional<std::size_t> companion) -> const SourceEntry& {
        const auto& item = item_of(ref);
        return companion ? item.companions[*companion].entry : item.entry;
    };

    // Compare, puis supprime si identique. Faux s'il faut tout arrêter.
    const auto settle = [&](CleanupEntry& entry, const FileRef& reference,
                            std::optional<std::size_t> reference_companion) {
        const auto& doomed = entry_of(entry.media, entry.companion);
        const auto& kept = entry_of(reference, reference_companion);
        const auto compare = [&] {
            return compare_files({side_source(entry.media.side), doomed.relative_path, doomed.size},
                                 {side_source(reference.side), kept.relative_path, kept.size}, stop);
        };
        const auto comparison = compare();
        switch (comparison.outcome) {
        case Comparison::identical:
            break;
        case Comparison::different:
        case Comparison::changed:
            entry.outcome = CleanupEntry::Outcome::not_identical;
            return true;
        case Comparison::unreadable:
            entry.outcome = CleanupEntry::Outcome::unreadable;
            entry.error = comparison.error;
            return true;
        case Comparison::interrupted:
            return false;
        }
        entry.outcome = CleanupEntry::Outcome::removed;
        entry.deletion = delete_from_source(deleter, side_source(entry.media.side), doomed.relative_path,
                                            permanent_deletion_confirmed, entry.error,
                                            [&] { return compare().outcome == Comparison::identical; });
        return true;
    };

    // L'arrêt se lit dans la comparaison, qui le vérifie avant de rien lire.
    for (const auto& deletion : plan.deletions) {
        CleanupEntry media_entry;
        media_entry.media = deletion.doomed;
        if (!settle(media_entry, deletion.reference, std::nullopt)) {
            report.interrupted = true;
            return report;
        }
        report.entries.push_back(media_entry);
        const bool media_gone = media_entry.outcome == CleanupEntry::Outcome::removed && gone(media_entry.deletion);

        for (const auto& companion : plan.companion_deletions) {
            if (companion.doomed.carrier != deletion.doomed)
                continue;
            CleanupEntry entry;
            entry.media = deletion.doomed;
            entry.companion = companion.doomed.index;
            if (!media_gone) {
                entry.outcome = CleanupEntry::Outcome::carrier_kept;
            } else if (!settle(entry, companion.twin.carrier, companion.twin.index)) {
                report.interrupted = true;
                return report;
            }
            report.entries.push_back(entry);
        }
    }
    return report;
}

} // namespace transfertphoto
