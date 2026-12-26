#include "core/source_io.hpp"

#include "core/tiff_structure.hpp"

#include <exiv2/error.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace transfertphoto {
namespace {

constexpr std::string_view raf_magic = "FUJIFILMCCD-RAW";

} // namespace

// Un fichier local projeté en mémoire, en lecture seule. Le système ne lit
// que les pages qu'on touche.
class SourceIo::MappedFile {
public:
    MappedFile() = default;
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    ~MappedFile() { unmap(); }

    // Faux si le fichier ne s'ouvre pas ou ne se projette pas.
    bool map(const std::filesystem::path& path)
    {
#ifdef _WIN32
        const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER length{};
        if (!::GetFileSizeEx(file, &length)) {
            ::CloseHandle(file);
            return false;
        }
        size_ = static_cast<std::uint64_t>(length.QuadPart);
        // Un fichier vide ne se projette pas ; il n'y a rien à lire.
        if (size_ == 0) {
            ::CloseHandle(file);
            return true;
        }
        const HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        ::CloseHandle(file);
        if (mapping == nullptr)
            return false;
        // La vue garde la projection en vie après la fermeture des descripteurs.
        data_ = static_cast<const Exiv2::byte*>(::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        ::CloseHandle(mapping);
        return data_ != nullptr;
#else
        const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (file < 0)
            return false;
        struct stat status {};
        if (::fstat(file, &status) != 0) {
            ::close(file);
            return false;
        }
        size_ = static_cast<std::uint64_t>(status.st_size);
        if (size_ == 0) {
            ::close(file);
            return true;
        }
        void* address = ::mmap(nullptr, static_cast<std::size_t>(size_), PROT_READ, MAP_PRIVATE, file, 0);
        ::close(file);
        if (address == MAP_FAILED)
            return false;
        data_ = static_cast<const Exiv2::byte*>(address);
        return true;
#endif
    }

    void unmap()
    {
        if (data_ != nullptr) {
#ifdef _WIN32
            ::UnmapViewOfFile(data_);
#else
            ::munmap(const_cast<Exiv2::byte*>(data_), static_cast<std::size_t>(size_));
#endif
        }
        data_ = nullptr;
        size_ = 0;
    }

    [[nodiscard]] const Exiv2::byte* data() const { return data_; }
    [[nodiscard]] std::uint64_t size() const { return size_; }

private:
    const Exiv2::byte* data_ = nullptr;
    std::uint64_t size_ = 0;
};

SourceIo::SourceIo(Source& source, std::string relative_path, std::uint64_t size)
    : SourceIo(source, std::move(relative_path), 0, size)
{
}

SourceIo::SourceIo(Source& source, std::string relative_path, std::uint64_t start, std::uint64_t size)
    : source_(source), relative_path_(std::move(relative_path)), start_(start), size_(size),
      file_(source.open_file(relative_path_))
{
}

SourceIo::~SourceIo() = default;

int SourceIo::open()
{
    open_ = true;
    position_ = 0;
    eof_ = false;
    failed_ = false;
    return 0;
}

int SourceIo::close()
{
    munmap();
    open_ = false;
    return 0;
}

size_t SourceIo::write(const Exiv2::byte* /*data*/, size_t /*count*/)
{
    return 0;
}

size_t SourceIo::write(Exiv2::BasicIo& /*source*/)
{
    return 0;
}

int SourceIo::putb(Exiv2::byte /*data*/)
{
    return EOF;
}

void SourceIo::transfer(Exiv2::BasicIo& /*source*/)
{
    throw Exiv2::Error(Exiv2::ErrorCode::kerFunctionNotSupported, "SourceIo::transfer");
}

bool SourceIo::load_block(std::uint64_t index)
{
    if (block_loaded_ && block_index_ == index)
        return true;

    const auto start = index * block_size;
    const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(block_size, size_ - start));
    if (has_image_block(index)) {
        block_.assign(image_.get() + start, image_.get() + start + wanted);
    } else {
        block_.resize(wanted);
        std::error_code error;
        const auto count = file_->read(start_ + start, std::as_writable_bytes(std::span(block_)), error);
        if (error) {
            source_error_ = error;
            block_loaded_ = false;
            return false;
        }
        block_.resize(count);
    }
    block_index_ = index;
    block_loaded_ = true;
    return true;
}

size_t SourceIo::read(Exiv2::byte* buffer, size_t count)
{
    size_t done = 0;
    while (done < count) {
        if (position_ >= size_) {
            eof_ = true;
            break;
        }
        const std::uint64_t index = position_ / block_size;
        if (!load_block(index)) {
            failed_ = true;
            break;
        }
        const auto start = static_cast<std::size_t>(position_ - index * block_size);
        // Fichier plus court que la taille annoncée : il a changé depuis le
        // parcours. On s'arrête là comme à une fin de fichier.
        if (start >= block_.size()) {
            eof_ = true;
            break;
        }
        const auto available = static_cast<std::uint64_t>(block_.size() - start);
        const auto step = static_cast<std::size_t>(
            std::min({static_cast<std::uint64_t>(count - done), available, size_ - position_}));
        std::memcpy(buffer + done, block_.data() + start, step);
        done += step;
        position_ += step;
    }
    return done;
}

Exiv2::DataBuf SourceIo::read(size_t count)
{
    Exiv2::DataBuf buffer(count);
    const auto done = read(buffer.data(), count);
    buffer.resize(done);
    return buffer;
}

int SourceIo::getb()
{
    Exiv2::byte value = 0;
    return read(&value, 1) == 1 ? value : EOF;
}

int SourceIo::seek(int64_t offset, Position from)
{
    int64_t base = 0;
    switch (from) {
    case Position::beg:
        base = 0;
        break;
    case Position::cur:
        base = static_cast<int64_t>(position_);
        break;
    case Position::end:
        base = static_cast<int64_t>(size_);
        break;
    }
    // Les décalages viennent du fichier lu : ils peuvent être absurdes.
    if ((offset > 0 && base > std::numeric_limits<int64_t>::max() - offset))
        return 1;
    const int64_t target = base + offset;
    if (target < 0)
        return 1;
    if (static_cast<std::uint64_t>(target) > size_) {
        eof_ = true;
        return 1;
    }
    position_ = static_cast<std::uint64_t>(target);
    eof_ = false;
    return 0;
}

Exiv2::byte* SourceIo::mmap(bool writeable)
{
    if (writeable)
        throw Exiv2::Error(Exiv2::ErrorCode::kerFunctionNotSupported, "SourceIo::mmap");

    // Exiv2 ne fait qu'y lire : la projection est en lecture seule, et la copie
    // n'est jamais modifiée.
    if (mapped_)
        return const_cast<Exiv2::byte*>(mapped_->data());
    if (image_)
        return image_.get();

    const auto local = start_ == 0 ? source_.local_path(relative_path_) : std::nullopt;
    if (local) {
        auto mapped = std::make_unique<MappedFile>();
        if (mapped->map(*local)) {
            // Un fichier qui n'a plus la taille annoncée ferait lire Exiv2
            // au-delà de la projection.
            if (mapped->size() != size_)
                throw Exiv2::Error(Exiv2::ErrorCode::kerFailedToReadImageData);
            mapped_ = std::move(mapped);
            return const_cast<Exiv2::byte*>(mapped_->data());
        }
    }

    make_image();
    return image_.get();
}

void SourceIo::make_image()
{
    if (size_ > std::numeric_limits<std::size_t>::max() - block_size)
        throw Exiv2::Error(Exiv2::ErrorCode::kerFailedToReadImageData);
    // calloc() : des pages à zéro que le système ne fournit que si on y touche.
    image_.reset(static_cast<Exiv2::byte*>(std::calloc(static_cast<std::size_t>(std::max<std::uint64_t>(size_, 1)), 1)));
    if (!image_)
        throw Exiv2::Error(Exiv2::ErrorCode::kerFailedToReadImageData);
    image_blocks_.assign(static_cast<std::size_t>((size_ + block_size - 1) / block_size), false);
    image_whole_ = false;

    // Un CR3 et un RAF se lisent par morceaux : Exiv2 ne demande leur image que
    // pour les aperçus, qu'il sait situer.
    constexpr std::string_view cr3 = "ftypcrx ";
    const auto starts = [&](std::string_view magic, std::uint64_t at) {
        return size_ >= at + magic.size() && load(at, magic.size())
               && std::memcmp(image_.get() + at, magic.data(), magic.size()) == 0;
    };
    const auto load_tiff = [this](std::uint64_t offset, std::uint64_t count) -> const std::uint8_t* {
        count = std::min(count, offset < size_ ? size_ - offset : 0);
        return count > 0 && load(offset, count) ? image_.get() + offset : nullptr;
    };
    if (load_tiff_structure(size_, load_tiff) || starts(cr3, 4) || starts(raf_magic, 0)) {
        image_whole_ = std::ranges::find(image_blocks_, false) == image_blocks_.end();
        return;
    }
    if (load_all())
        return;
    image_.reset();
    throw Exiv2::Error(Exiv2::ErrorCode::kerFailedToReadImageData);
}

bool SourceIo::has_image_block(std::uint64_t index) const
{
    return image_ && image_blocks_[static_cast<std::size_t>(index)];
}

bool SourceIo::load(std::uint64_t offset, std::uint64_t count)
{
    if (!image_ || offset > size_ || count > size_ - offset)
        return false;
    if (count == 0 || image_whole_)
        return true;
    const auto last = (offset + count - 1) / block_size;
    for (auto index = offset / block_size; index <= last; ++index) {
        if (has_image_block(index))
            continue;
        const auto start = index * block_size;
        const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(block_size, size_ - start));
        // Le type du fichier s'est lu par read() : ce bloc est peut-être là.
        if (!load_block(index) || block_.size() != wanted)
            return false;
        std::ranges::copy(block_, image_.get() + start);
        image_blocks_[static_cast<std::size_t>(index)] = true;
    }
    return true;
}

bool SourceIo::load_all()
{
    if (!load(0, size_))
        return false;
    image_whole_ = true;
    return true;
}

std::optional<SourceIo::Range> SourceIo::jpeg_inside_raf(Source& source, std::string_view relative_path,
                                                         std::uint64_t size)
{
    // Après l'en-tête, à l'octet 84, le décalage du JPEG puis sa taille, en
    // gros-boutiste.
    std::array<std::uint8_t, 92> head{};
    std::error_code error;
    if (size < head.size()
        || source.read_range(relative_path, 0, std::as_writable_bytes(std::span(head)), error) != head.size()
        || std::memcmp(head.data(), raf_magic.data(), raf_magic.size()) != 0)
        return std::nullopt;
    const auto u32 = [&](std::size_t at) {
        return std::uint64_t{head[at]} << 24 | std::uint64_t{head[at + 1]} << 16 | std::uint64_t{head[at + 2]} << 8
               | head[at + 3];
    };
    const Range range{u32(84), u32(88)};
    if (range.start < head.size() || range.size == 0 || range.start > size || range.size > size - range.start)
        return std::nullopt;
    return range;
}

std::optional<std::uint64_t> SourceIo::find(std::span<const Exiv2::byte> copied) const
{
    // Exiv2 force le premier octet d'un aperçu à 0xFF : je cherche la suite.
    constexpr std::size_t needle_size = 64;
    if (!image_ || copied.size() <= needle_size)
        return std::nullopt;
    const auto as_text = [](std::span<const Exiv2::byte> bytes) {
        return std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    const auto rest = copied.subspan(1);
    const auto needle = as_text(rest.first(needle_size));
    for (std::size_t block = 0; block < image_blocks_.size();) {
        if (!image_blocks_[block]) {
            ++block;
            continue;
        }
        auto end = block;
        while (end < image_blocks_.size() && image_blocks_[end])
            ++end;
        const auto from = block * block_size;
        const auto run = as_text(bytes(from, std::min<std::uint64_t>(end * block_size, size_) - from));
        for (auto at = run.find(needle); at != std::string_view::npos; at = run.find(needle, at + 1)) {
            const auto position = from + at;
            if (position > 0 && rest.size() <= size_ - position
                && std::memcmp(image_.get() + position, rest.data(), rest.size()) == 0)
                return position - 1;
        }
        block = end;
    }
    return std::nullopt;
}

std::span<const Exiv2::byte> SourceIo::bytes(std::uint64_t offset, std::uint64_t count) const
{
    return {image_.get() + offset, static_cast<std::size_t>(count)};
}

int SourceIo::munmap()
{
    mapped_.reset();
    return 0;
}

size_t SourceIo::tell() const
{
    return static_cast<size_t>(position_);
}

size_t SourceIo::size() const
{
    return static_cast<size_t>(size_);
}

bool SourceIo::isopen() const
{
    return open_;
}

int SourceIo::error() const
{
    return failed_ ? 1 : 0;
}

bool SourceIo::eof() const
{
    return eof_;
}

const std::string& SourceIo::path() const noexcept
{
    return relative_path_;
}

void SourceIo::populateFakeData()
{
}

} // namespace transfertphoto
