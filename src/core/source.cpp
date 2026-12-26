#include "core/source.hpp"

namespace transfertphoto {
namespace {

// Pour une source qui ne sait pas garder un fichier ouvert.
class RangeFile final : public SourceFile {
public:
    RangeFile(Source& source, std::string_view relative_path) : source_(source), path_(relative_path) {}

    std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
    {
        return source_.read_range(path_, offset, buffer, error);
    }

private:
    Source& source_;
    std::string path_;
};

} // namespace

std::unique_ptr<SourceFile> Source::open_file(std::string_view relative_path)
{
    return std::make_unique<RangeFile>(*this, relative_path);
}

} // namespace transfertphoto
