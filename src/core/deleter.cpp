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

} // namespace transfertphoto
