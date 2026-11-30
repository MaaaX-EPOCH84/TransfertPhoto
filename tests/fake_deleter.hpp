#pragma once

// Une corbeille de remplacement : elle efface le fichier comme le ferait la
// vraie, mais retient ce qu'on lui a confié, et peut se dire absente.

#include "core/deleter.hpp"

#include <filesystem>
#include <set>
#include <system_error>
#include <vector>

namespace test_support {

class FakeDeleter final : public transfertphoto::Deleter {
public:
    bool trash_available = true;
    std::set<std::filesystem::path> failing; // la corbeille refuse ceux-là
    std::vector<std::filesystem::path> trashed;
    std::vector<std::filesystem::path> removed;

    transfertphoto::TrashResult trash(const std::filesystem::path& file) override
    {
        if (!trash_available)
            return {transfertphoto::TrashOutcome::unavailable, {}};
        if (failing.contains(file))
            return {transfertphoto::TrashOutcome::failed, std::make_error_code(std::errc::permission_denied)};
        std::error_code error;
        if (!std::filesystem::remove(file, error))
            return {transfertphoto::TrashOutcome::failed,
                    error ? error : std::make_error_code(std::errc::no_such_file_or_directory)};
        trashed.push_back(file);
        return {transfertphoto::TrashOutcome::trashed, {}};
    }

    std::error_code remove(const std::filesystem::path& file) override
    {
        std::error_code error;
        if (!std::filesystem::remove(file, error) && !error)
            error = std::make_error_code(std::errc::no_such_file_or_directory);
        if (!error)
            removed.push_back(file);
        return error;
    }
};

} // namespace test_support
