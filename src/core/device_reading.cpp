#include "core/device_reading.hpp"

#include <algorithm>
#include <utility>

namespace transfertphoto {
namespace {

// Un index au début, un autre à la fin, et la lecture en cours : quelques blocs
// suffisent à un lecteur qui va et vient.
constexpr std::size_t kept_blocks = 8;

// Ce que bytes, qui commence à start dans le fichier, a pour cette lecture.
std::size_t copy_from(std::span<const std::byte> bytes, std::uint64_t start, std::uint64_t offset,
                      std::span<std::byte> buffer)
{
    if (offset < start || offset - start >= bytes.size())
        return 0;
    const auto from = bytes.subspan(static_cast<std::size_t>(offset - start));
    const auto count = std::min(from.size(), buffer.size());
    std::ranges::copy(from.first(count), buffer.begin());
    return count;
}

// Lit jusqu'à remplir le tampon ou atteindre la fin du fichier.
std::size_t read_fully(SourceFile& file, std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error)
{
    std::size_t done = 0;
    error.clear();
    while (done < buffer.size()) {
        const auto count = file.read(offset + done, buffer.subspan(done), error);
        if (error)
            return 0;
        if (count == 0)
            break;
        done += count;
    }
    return done;
}

} // namespace

class KeptFileSource::View final : public SourceFile {
public:
    explicit View(KeptFileSource& owner) : owner_(owner) {}

    std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
    {
        return owner_.read_kept(offset, buffer, error);
    }

private:
    KeptFileSource& owner_;
};

KeptFileSource::KeptFileSource(Source& source, std::string relative_path)
    : ForwardingSource(source), path_(std::move(relative_path)), file_(source.open_file(path_)),
      returns_(source.return_count())
{
}

std::unique_ptr<SourceFile> KeptFileSource::open_file(std::string_view relative_path)
{
    if (relative_path == path_)
        return std::make_unique<View>(*this);
    return source_.open_file(relative_path);
}

void KeptFileSource::keep_whole(std::uint64_t size)
{
    if (!source_.is_device())
        return;
    // Un octet de plus que prévu : un fichier qui a grandi se verra.
    std::vector<std::byte> bytes(static_cast<std::size_t>(size) + 1);
    std::error_code error;
    const auto count = read_fully(*file_, 0, bytes, error);
    if (error)
        return;
    forget_if_returned();
    if (count <= size) {
        bytes.resize(count);
        whole_ = std::move(bytes);
    }
}

std::size_t KeptFileSource::read_kept(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error)
{
    error.clear();
    forget_if_returned();
    if (whole_)
        return copy_from(*whole_, 0, offset, buffer);
    if (!source_.is_device() || buffer.empty() || buffer.size() > device_block_size)
        return file_->read(offset, buffer, error);

    std::size_t done = 0;
    while (done < buffer.size()) {
        const auto position = offset + done;
        const auto returns_before = returns_;
        const auto* block = block_at(position / device_block_size, error);
        if (block == nullptr)
            return 0;
        // Revenu entre deux blocs, ce n'est peut-être plus le même fichier.
        if (returns_ != returns_before) {
            done = 0;
            continue;
        }
        const auto count = copy_from(block->bytes, block->index * device_block_size, position, buffer.subspan(done));
        done += count;
        if (count == 0 || block->bytes.size() < device_block_size)
            break;
    }
    return done;
}

const KeptFileSource::Block* KeptFileSource::block_at(std::uint64_t index, std::error_code& error)
{
    ++uses_;
    if (const auto known = std::ranges::find(blocks_, index, &Block::index); known != blocks_.end()) {
        known->used = uses_;
        return &*known;
    }
    std::vector<std::byte> bytes(device_block_size);
    bytes.resize(read_fully(*file_, index * device_block_size, bytes, error));
    if (error)
        return nullptr;
    forget_if_returned();
    if (blocks_.size() < kept_blocks) {
        blocks_.push_back({index, uses_, std::move(bytes)});
        return &blocks_.back();
    }
    auto& oldest = *std::ranges::min_element(blocks_, {}, &Block::used);
    oldest = {index, uses_, std::move(bytes)};
    return &oldest;
}

void KeptFileSource::forget_if_returned()
{
    if (source_.return_count() == returns_)
        return;
    returns_ = source_.return_count();
    blocks_.clear();
    whole_.reset();
}

class HeadCacheSource::HeadFile final : public SourceFile {
public:
    HeadFile(HeadCacheSource& owner, std::string_view relative_path) : owner_(owner), path_(relative_path) {}

    std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
    {
        error.clear();
        owner_.forget_if_returned();
        const auto known = owner_.heads_.find(path_);
        if (known != owner_.heads_.end()) {
            const auto& head = known->second;
            // Un début plus court qu'un bloc est le fichier entier.
            if (head.size() < device_block_size
                || (offset < head.size() && buffer.size() <= head.size() - static_cast<std::size_t>(offset)))
                return copy_from(head, 0, offset, buffer);
            return file().read(offset, buffer, error);
        }
        if (offset + buffer.size() > device_block_size || owner_.kept_ + device_block_size > owner_.budget_)
            return file().read(offset, buffer, error);

        std::vector<std::byte> head(device_block_size);
        head.resize(read_fully(file(), 0, head, error));
        if (error)
            return 0;
        owner_.forget_if_returned();
        head.shrink_to_fit();
        owner_.kept_ += head.size();
        const auto& kept = owner_.heads_.insert_or_assign(path_, std::move(head)).first->second;
        return copy_from(kept, 0, offset, buffer);
    }

private:
    SourceFile& file()
    {
        if (!file_)
            file_ = owner_.source_.open_file(path_);
        return *file_;
    }

    HeadCacheSource& owner_;
    std::string path_;
    std::unique_ptr<SourceFile> file_;
};

HeadCacheSource::HeadCacheSource(Source& source, std::size_t budget)
    : ForwardingSource(source), budget_(budget), returns_(source.return_count())
{
}

std::unique_ptr<SourceFile> HeadCacheSource::open_file(std::string_view relative_path)
{
    if (!source_.is_device())
        return source_.open_file(relative_path);
    return std::make_unique<HeadFile>(*this, relative_path);
}

void HeadCacheSource::forget_if_returned()
{
    if (source_.return_count() == returns_)
        return;
    returns_ = source_.return_count();
    heads_.clear();
    kept_ = 0;
}

} // namespace transfertphoto
