#include "core/deleter.hpp"

namespace transfertphoto {

DeletionOutcome delete_file(Deleter& deleter, const std::filesystem::path& file, bool permanent_deletion_confirmed,
                            std::error_code& error)
{
    error.clear();
    const auto trashed = deleter.trash(file);
    switch (trashed.outcome) {
    case TrashOutcome::trashed:
        return DeletionOutcome::trashed;
    case TrashOutcome::failed:
        error = trashed.error;
        return DeletionOutcome::failed;
    case TrashOutcome::unavailable:
        break;
    }
    if (!permanent_deletion_confirmed)
        return DeletionOutcome::no_trash;
    error = deleter.remove(file);
    return error ? DeletionOutcome::failed : DeletionOutcome::deleted;
}

DeletionOutcome delete_from_source(Deleter& deleter, Source& source, std::string_view relative_path,
                                   bool permanent_deletion_confirmed, std::error_code& error)
{
    if (const auto local = source.local_path(relative_path))
        return delete_file(deleter, *local, permanent_deletion_confirmed, error);
    error.clear();
    if (!permanent_deletion_confirmed)
        return DeletionOutcome::no_trash;
    error = source.remove_permanently(relative_path);
    if (error == std::errc::operation_not_supported) {
        error.clear();
        return DeletionOutcome::unsupported;
    }
    return error ? DeletionOutcome::failed : DeletionOutcome::deleted;
}

} // namespace transfertphoto
