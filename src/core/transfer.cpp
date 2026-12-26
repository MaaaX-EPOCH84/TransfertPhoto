#include "core/transfer.hpp"

#include "core/byte_compare.hpp"
#include "core/destination_path.hpp"
#include "core/directory_source.hpp"

#include <algorithm>
#include <set>
#include <span>

namespace fs = std::filesystem;

namespace transfertphoto {
namespace {

fs::path from_utf8(std::string_view text)
{
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string to_utf8(const fs::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::string file_name(const std::string& relative_path)
{
    const auto slash = relative_path.rfind('/');
    return slash == std::string::npos ? relative_path : relative_path.substr(slash + 1);
}

// Les noms du dossier tels qu'ils sont maintenant, pour repartir d'eux quand
// un nom a été pris entre le récapitulatif et la copie.
std::vector<std::string> names_in(const fs::path& folder)
{
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        names.push_back(to_utf8(entry.path().filename()));
    }
    return names;
}

bool arrived(const CopiedFile& file, bool verify)
{
    return file.outcome == CopyResult::Outcome::copied && (!verify || file.verified);
}

bool all_arrived(const FileTransfer& transfer, bool verify)
{
    return arrived(transfer.media, verify)
           && std::ranges::all_of(transfer.companions, [&](const CopiedFile& c) { return arrived(c, verify); });
}

bool gone(DeletionOutcome outcome)
{
    return outcome == DeletionOutcome::trashed || outcome == DeletionOutcome::deleted;
}

// Le fichier a encore, à l'octet près, la taille relevée à l'inventaire.
bool has_same_size(Source& source, const SourceEntry& entry)
{
    std::byte probe{};
    std::error_code error;
    if (entry.size > 0
        && source.read_range(entry.relative_path, entry.size - 1, std::span(&probe, 1), error) != 1)
        return false;
    return source.read_range(entry.relative_path, entry.size, std::span(&probe, 1), error) == 0 && !error;
}

} // namespace

bool FileTransfer::succeeded() const noexcept
{
    if (media.outcome != CopyResult::Outcome::copied)
        return false;
    return std::ranges::all_of(companions,
                               [](const CopiedFile& c) { return c.outcome == CopyResult::Outcome::copied; });
}

std::vector<const FileTransfer*> TransferReport::failures() const
{
    std::vector<const FileTransfer*> failed;
    for (const auto& file : files) {
        if (!file.succeeded())
            failed.push_back(&file);
    }
    return failed;
}

TransferReport run_transfer(const TransferRequest& request, std::stop_token stop,
                            const std::function<void(const TransferProgress&)>& on_progress)
{
    TransferReport report;
    std::error_code error;
    if (fs::exists(request.destination_root, error))
        report.leftovers_removed = remove_leftover_temporaries(request.destination_root);

    report.cleanup = clean_duplicates(request.source, request.source_inventory, request.destination,
                                      request.destination_inventory, request.plan.duplicates, request.deleter,
                                      request.permanent_deletion_confirmed, stop);
    // Un arrêt demandé pendant qu'on attend le retour de la source est un
    // abandon : c'est elle qui manque.
    const auto stopped = [&] {
        return request.source.is_available() ? ScanOutcome::interrupted : ScanOutcome::source_unavailable;
    };
    if (report.cleanup.interrupted) {
        report.outcome = stopped();
        return report;
    }

    const bool move = request.options.mode == TransferMode::move;
    const bool verify = request.options.verify_copies || move;
    TransferProgress progress;
    progress.files_total = request.plan.operations.size();
    progress.bytes_total = request.plan.bytes_to_write * (verify ? 2 : 1);
    const auto on_bytes = [&](std::uint64_t bytes) {
        progress.bytes_done += bytes;
        if (on_progress)
            on_progress(progress);
    };

    // Copie un fichier de la source ; rend aussi l'issue brute.
    const auto copy = [&](const SourceEntry& entry, const fs::path& folder, const std::string& name) {
        CopiedFile file;
        file.source_path = entry.relative_path;
        const auto bytes_before = progress.bytes_done;
        CopyResult result;
        for (;;) {
            result = copy_safely(
                {request.source, entry.relative_path, entry.size, entry.modified, folder, name, verify}, stop, on_bytes);
            if (result.outcome != CopyResult::Outcome::source_returned)
                break;
            progress.bytes_done = bytes_before;
        }
        file.outcome = result.outcome;
        file.error = result.error;
        file.verified = result.verified;
        file.destination = result.path;
        return file;
    };

    // Faux s'il faut tout arrêter ; pose alors l'issue du transfert.
    const auto must_stop = [&](const CopiedFile& file) {
        if (file.outcome == CopyResult::Outcome::interrupted) {
            report.outcome = ScanOutcome::interrupted;
            return true;
        }
        if (file.outcome == CopyResult::Outcome::read_failed && !request.source.is_available()) {
            report.outcome = ScanOutcome::source_unavailable;
            return true;
        }
        return false;
    };

    for (const auto& operation : request.plan.operations) {
        if (stop.stop_requested()) {
            report.outcome = stopped();
            return report;
        }
        const auto& item = request.source_inventory.media[operation.media_index];
        const fs::path folder = request.destination_root / from_utf8(operation.folder);
        FileTransfer transfer;
        transfer.media_index = operation.media_index;

        // Les retours de la source au moment de chaque copie : la photo, puis
        // ses accompagnants.
        std::vector<std::uint64_t> returns;

        // La photo, sous le nom prévu, ou le suivant s'il a été pris entre-temps.
        std::string name = operation.name;
        std::vector<std::string> companion_names = operation.companion_names;
        for (int attempt = 0;; ++attempt) {
            transfer.media = copy(item.entry, folder, name);
            if (transfer.media.outcome != CopyResult::Outcome::name_taken || attempt == 5)
                break;
            std::vector<std::string> originals;
            for (const auto& companion : item.companions)
                originals.push_back(file_name(companion.entry.relative_path));
            NameAllocator names(names_in(folder));
            auto allocated = names.allocate("", file_name(item.entry.relative_path), originals);
            name = std::move(allocated.name);
            companion_names = std::move(allocated.companions);
        }
        returns.push_back(request.source.return_count());
        if (must_stop(transfer.media)) {
            report.files.push_back(std::move(transfer));
            return report;
        }

        // Les accompagnants, seulement si leur photo est arrivée.
        if (transfer.media.outcome == CopyResult::Outcome::copied) {
            for (std::size_t c = 0; c < item.companions.size(); ++c) {
                transfer.companions.push_back(copy(item.companions[c].entry, folder, companion_names[c]));
                returns.push_back(request.source.return_count());
                if (must_stop(transfer.companions.back())) {
                    report.files.push_back(std::move(transfer));
                    return report;
                }
            }
        }

        // En déplacement, l'original ne part qu'avec tout son groupe arrivé.
        if (move && all_arrived(transfer, verify)) {
            const auto remove_original = [&](CopiedFile& file, const SourceEntry& entry, std::uint64_t returns_then) {
                // Une source revenue depuis la copie n'a peut-être plus le même
                // fichier sous ce nom : il se compare alors à sa copie.
                const auto same_as_copy = [&] {
                    DirectorySource folder_source(file.destination.parent_path());
                    const auto name_there = to_utf8(file.destination.filename());
                    return compare_files({request.source, entry.relative_path, entry.size},
                                         {folder_source, name_there, entry.size}, stop)
                               .outcome
                           == Comparison::identical;
                };
                if (request.source.return_count() != returns_then && !same_as_copy()) {
                    file.source_deletion = DeletionOutcome::unconfirmed;
                    return;
                }
                file.source_deletion =
                    delete_from_source(request.deleter, request.source, file.source_path,
                                       request.permanent_deletion_confirmed, file.deletion_error, same_as_copy);
            };
            remove_original(transfer.media, item.entry, returns[0]);
            for (std::size_t c = 0; c < transfer.companions.size(); ++c)
                remove_original(transfer.companions[c], item.companions[c].entry, returns[c + 1]);
        }

        report.files.push_back(std::move(transfer));
        ++progress.files_done;
        if (on_progress)
            on_progress(progress);
    }

    // Les photos écartées des séries, une fois sûr qu'une photo gardée de
    // leur série est arrivée : c'est la seule garantie, elles n'ont pas de
    // copie identique.
    if (!move || !request.options.trash_set_aside)
        return report;
    std::set<std::size_t> safe;
    for (const auto& transfer : report.files)
        if (all_arrived(transfer, verify))
            safe.insert(transfer.media_index);
    for (const auto& trim : request.plan.series) {
        const bool series_safe = std::ranges::any_of(trim.kept, [&](std::size_t i) { return safe.contains(i); });
        for (const auto index : trim.set_aside) {
            if (stop.stop_requested()) {
                report.outcome = stopped();
                return report;
            }
            const auto& item = request.source_inventory.media[index];
            const auto remove = [&](SetAsideEntry& entry, const SourceEntry& file) {
                entry.outcome = SetAsideEntry::Outcome::removed;
                // Un appareil supprime pour de bon, et sa carte a pu changer
                // depuis l'analyse : les mêmes noms y reviennent. Rien ici à
                // quoi comparer le fichier, sinon sa taille.
                const auto same_size = [&] { return has_same_size(request.source, file); };
                if (request.permanent_deletion_confirmed && !request.source.local_path(file.relative_path)
                    && !same_size()) {
                    entry.deletion = DeletionOutcome::unconfirmed;
                    return;
                }
                entry.deletion = delete_from_source(request.deleter, request.source, file.relative_path,
                                                    request.permanent_deletion_confirmed, entry.error, same_size);
            };
            SetAsideEntry media_entry;
            media_entry.media_index = index;
            media_entry.series = trim.number;
            if (series_safe)
                remove(media_entry, item.entry);
            else
                media_entry.outcome = SetAsideEntry::Outcome::series_unsafe;
            report.set_aside.push_back(media_entry);
            const bool media_gone =
                media_entry.outcome == SetAsideEntry::Outcome::removed && gone(media_entry.deletion);
            for (std::size_t c = 0; c < item.companions.size(); ++c) {
                SetAsideEntry entry;
                entry.media_index = index;
                entry.companion = c;
                entry.series = trim.number;
                if (media_gone)
                    remove(entry, item.companions[c].entry);
                else
                    entry.outcome = SetAsideEntry::Outcome::carrier_kept;
                report.set_aside.push_back(entry);
            }
        }
    }
    return report;
}

} // namespace transfertphoto
