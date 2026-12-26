#include "core/journal.hpp"

#include "core/version.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace transfertphoto {
namespace {

std::string utf8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::string with_error(std::string text, const std::error_code& error)
{
    if (error)
        text += " (" + error.message() + ")";
    return text;
}

std::string copy_text(const CopiedFile& file)
{
    switch (file.outcome) {
    case CopyResult::Outcome::copied:
        return file.verified ? "copié, vérifié" : "copié";
    case CopyResult::Outcome::name_taken:
        return "échec : le nom était pris";
    case CopyResult::Outcome::read_failed:
        return with_error("échec : l'original n'a pas pu être lu", file.error);
    case CopyResult::Outcome::write_failed:
        return with_error("échec : la copie n'a pas pu être écrite", file.error);
    case CopyResult::Outcome::changed:
        return "échec : l'original a changé depuis l'analyse";
    case CopyResult::Outcome::verify_failed:
        return "échec : la copie relue ne concordait pas, elle a été effacée";
    case CopyResult::Outcome::interrupted:
        return "interrompu";
    case CopyResult::Outcome::source_returned:
        return "échec : la source s'est absentée pendant la copie";
    }
    return "?";
}

std::string deletion_text(DeletionOutcome outcome, const std::error_code& error)
{
    switch (outcome) {
    case DeletionOutcome::trashed:
        return "mis à la corbeille";
    case DeletionOutcome::deleted:
        return "supprimé définitivement";
    case DeletionOutcome::no_trash:
        return "gardé : pas de corbeille, suppression définitive non confirmée";
    case DeletionOutcome::unsupported:
        return "gardé : suppression impossible sur cet appareil";
    case DeletionOutcome::failed:
        return with_error("gardé : la suppression a échoué", error);
    case DeletionOutcome::unconfirmed:
        return "gardé : ce n'est peut-être plus le fichier analysé";
    }
    return "?";
}

bool gone(DeletionOutcome outcome)
{
    return outcome == DeletionOutcome::trashed || outcome == DeletionOutcome::deleted;
}

std::string copied_line(const CopiedFile& file, const std::string& planned, const fs::path& root)
{
    const std::string destination = file.outcome == CopyResult::Outcome::copied
                                        ? utf8(file.destination.lexically_relative(root))
                                        : planned;
    std::string line = "  " + file.source_path + " → " + destination + " : " + copy_text(file);
    if (file.source_deletion)
        line += ", original " + deletion_text(*file.source_deletion, file.deletion_error);
    return line + "\n";
}

std::string joined(const std::string& folder, const std::string& name)
{
    return folder.empty() ? name : folder + "/" + name;
}

} // namespace

fs::path journal_directory()
{
#if defined(_WIN32)
    // En caractères larges : un nom d'utilisateur accentué ne passerait pas
    // par la page de codes du système.
    std::wstring local(32'767, L'\0');
    const DWORD length = ::GetEnvironmentVariableW(L"LOCALAPPDATA", local.data(), static_cast<DWORD>(local.size()));
    if (length > 0 && length < local.size()) {
        local.resize(length);
        return fs::path(local) / "TransfertPhoto" / "Journaux";
    }
    return fs::temp_directory_path() / "TransfertPhoto" / "Journaux";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "/tmp") / "Library" / "Logs" / "TransfertPhoto";
#else
    if (const char* state = std::getenv("XDG_STATE_HOME"); state != nullptr && *state == '/')
        return fs::path(state) / "transfertphoto";
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "/tmp") / ".local" / "state" / "transfertphoto";
#endif
}

std::string journal_text(const JournalHeader& header, const TransferPlan& plan, const TransferReport& report,
                         const Inventory& source_inventory, const Inventory& destination_inventory)
{
    std::ostringstream out;
    const bool move = header.options.mode == TransferMode::move;
    const bool verify = move || header.options.verify_copies;

    out << "TransfertPhoto " << version() << " — journal du transfert\n";
    out << "Début : " << to_string(header.started) << "\n";
    out << "Source : " << header.source << "\n";
    out << "Destination : " << utf8(header.destination) << "\n";
    out << "Mode : " << (move ? "déplacement" : "copie") << " · "
        << (header.options.sort_by_date ? "classement par date" : "à plat")
        << (verify ? " · copies relues" : "")
        << (move && header.options.trash_set_aside ? " · écartées des séries à la corbeille" : "") << "\n";
    out << "Issue : "
        << (report.outcome == ScanOutcome::completed     ? "complet"
            : report.outcome == ScanOutcome::interrupted ? "interrompu"
                                                         : "source perdue en cours de route")
        << "\n";

    const auto path_of = [&](const FileRef& ref, std::optional<std::size_t> companion) {
        const auto& item = (ref.side == Side::source ? source_inventory : destination_inventory).media[ref.index];
        const auto& path = companion ? item.companions[*companion].entry.relative_path : item.entry.relative_path;
        return std::string(ref.side == Side::source ? "source : " : "destination : ") + path;
    };

    std::size_t cleaned = 0;
    if (!report.cleanup.entries.empty() || !plan.duplicates.companions_left.empty()) {
        out << "\nMénage des doublons\n";
        for (const auto& entry : report.cleanup.entries) {
            out << "  " << path_of(entry.media, entry.companion) << " : ";
            switch (entry.outcome) {
            case CleanupEntry::Outcome::removed:
                out << deletion_text(entry.deletion, entry.error);
                if (entry.deletion == DeletionOutcome::trashed || entry.deletion == DeletionOutcome::deleted)
                    ++cleaned;
                break;
            case CleanupEntry::Outcome::not_identical:
                out << "gardé : n'est pas identique à sa copie";
                break;
            case CleanupEntry::Outcome::unreadable:
                out << with_error("gardé : la comparaison n'a pas pu se faire", entry.error);
                break;
            case CleanupEntry::Outcome::carrier_kept:
                out << "gardé avec sa photo";
                break;
            }
            out << "\n";
        }
        for (const auto& left : plan.duplicates.companions_left)
            out << "  " << path_of(left.carrier, left.index) << " : gardé sur place, sans jumeau à côté de la copie gardée\n";
    }

    std::size_t transferred = 0;
    std::size_t companions = 0;
    std::size_t failed = 0;
    std::set<std::size_t> attempted;
    out << "\nTransfert\n";
    for (const auto& file : report.files) {
        attempted.insert(file.media_index);
        const FileOperation* operation = nullptr;
        for (const auto& candidate : plan.operations) {
            if (candidate.media_index == file.media_index) {
                operation = &candidate;
                break;
            }
        }
        const std::string folder = operation != nullptr ? operation->folder : std::string();
        out << copied_line(file.media, joined(folder, operation != nullptr ? operation->name : ""),
                           header.destination);
        for (std::size_t c = 0; c < file.companions.size(); ++c) {
            const std::string planned = operation != nullptr && c < operation->companion_names.size()
                                            ? joined(folder, operation->companion_names[c])
                                            : std::string();
            out << copied_line(file.companions[c], planned, header.destination);
            if (file.companions[c].outcome == CopyResult::Outcome::copied)
                ++companions;
        }
        if (file.succeeded())
            ++transferred;
        else
            ++failed;
    }

    const bool anything_left = plan.operations.size() > attempted.size() || !plan.duplicates.not_transferred.empty()
                               || !plan.skipped_for_date.empty();
    if (anything_left) {
        out << "\nNon transférés\n";
        for (const auto index : plan.duplicates.not_transferred)
            out << "  " << source_inventory.media[index].entry.relative_path << " : doublon, non transféré\n";
        for (const auto index : plan.skipped_for_date)
            out << "  " << source_inventory.media[index].entry.relative_path
                << " : écarté devant sa date invraisemblable\n";
        for (const auto& operation : plan.operations) {
            if (!attempted.contains(operation.media_index))
                out << "  " << source_inventory.media[operation.media_index].entry.relative_path
                    << " : non tenté, le transfert s'est arrêté avant\n";
        }
    }

    // Les photos écartées des séries, laissées sur la source ou parties.
    std::size_t set_aside_removed = 0;
    if (!plan.series.empty()) {
        const bool trashing = move && header.options.trash_set_aside;
        out << "\nÉcartées des séries\n";
        for (const auto& trim : plan.series) {
            for (const auto index : trim.set_aside) {
                const auto& item = source_inventory.media[index];
                const auto prefix = "  " + item.entry.relative_path + " : série " + std::to_string(trim.number) + ", ";
                const bool reached = std::ranges::any_of(
                    report.set_aside, [index](const SetAsideEntry& entry) { return entry.media_index == index; });
                if (!reached) {
                    out << prefix
                        << (trashing ? "laissée sur la source, le transfert s'est arrêté avant"
                                     : "laissée sur la source")
                        << "\n";
                    continue;
                }
                for (const auto& entry : report.set_aside) {
                    if (entry.media_index != index)
                        continue;
                    out << (entry.companion ? "  " + item.companions[*entry.companion].entry.relative_path + " : "
                                            : prefix);
                    switch (entry.outcome) {
                    case SetAsideEntry::Outcome::removed:
                        out << deletion_text(entry.deletion, entry.error);
                        if (!entry.companion && gone(entry.deletion))
                            ++set_aside_removed;
                        break;
                    case SetAsideEntry::Outcome::series_unsafe:
                        out << (trim.kept.empty() ? "laissée sur la source, aucune photo de la série n'est gardée"
                                                  : "laissée sur la source, aucune photo gardée de la série n'est "
                                                    "arrivée");
                        break;
                    case SetAsideEntry::Outcome::carrier_kept:
                        out << "gardé avec sa photo";
                        break;
                    }
                    out << "\n";
                }
            }
        }
    }

    out << "\nBilan\n"
        << "  photos et vidéos transférées : " << transferred << "\n"
        << "  accompagnants transférés : " << companions << "\n"
        << "  échecs : " << failed << "\n"
        << "  doublons non transférés : " << plan.duplicates.not_transferred.size() << "\n"
        << "  doublons supprimés au ménage : " << cleaned << "\n"
        << "  écartées pour leur date : " << plan.skipped_for_date.size() << "\n";
    if (!plan.series.empty())
        out << "  écartées des séries : " << plan.set_aside_count() << "\n"
            << "  écartées des séries retirées de la source : " << set_aside_removed << "\n";
    return out.str();
}

fs::path write_journal(const fs::path& directory, const JournalHeader& header, const std::string& text,
                       std::error_code& error)
{
    fs::create_directories(directory, error);
    if (error)
        return {};
    std::array<char, 32> stamp{};
    std::snprintf(stamp.data(), stamp.size(), "%04d-%02u-%02u %02u-%02u-%02u", header.started.year,
                  header.started.month, header.started.day, header.started.hour, header.started.minute,
                  header.started.second);
    for (unsigned number = 1; number < 1000; ++number) {
        const std::string name =
            std::string(stamp.data()) + (number == 1 ? "" : " (" + std::to_string(number) + ")") + ".txt";
        const fs::path path = directory / name;
        if (fs::exists(path, error))
            continue;
        std::ofstream file(path, std::ios::binary);
        file << text;
        file.close();
        if (!file) {
            error = std::make_error_code(std::errc::io_error);
            return {};
        }
        return path;
    }
    error = std::make_error_code(std::errc::file_exists);
    return {};
}

} // namespace transfertphoto
