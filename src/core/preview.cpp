#include "core/preview.hpp"

#include "core/source_io.hpp"

#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace transfertphoto {

namespace {

// Un JPEG commence par SOI ; ce qui ne le fait pas n'en est pas un, quoi
// qu'en disent les balises.
bool is_jpeg(std::span<const std::uint8_t> data) noexcept
{
    return data.size() > 4 && data[0] == 0xFF && data[1] == 0xD8;
}

// Le JPEG d'un aperçu en une seule bande compressée en JPEG (6 ou 7), tel
// qu'Exiv2 le rend dans un petit TIFF ; vide s'il n'est pas de cette forme.
std::span<const std::uint8_t> jpeg_inside_tiff(std::span<const std::uint8_t> tiff)
{
    const auto image = Exiv2::ImageFactory::open(tiff.data(), tiff.size());
    if (!image)
        return {};
    image->readMetadata();
    const auto& exif = image->exifData();
    const auto compression = exif.findKey(Exiv2::ExifKey("Exif.Image.Compression"));
    const auto offsets = exif.findKey(Exiv2::ExifKey("Exif.Image.StripOffsets"));
    const auto counts = exif.findKey(Exiv2::ExifKey("Exif.Image.StripByteCounts"));
    if (compression == exif.end() || offsets == exif.end() || counts == exif.end())
        return {};
    const auto scheme = compression->toInt64();
    if ((scheme != 6 && scheme != 7) || offsets->count() != 1 || counts->count() != 1)
        return {};
    const auto offset = offsets->toInt64();
    const auto count = counts->toInt64();
    if (offset < 0 || count <= 0 || static_cast<std::uint64_t>(offset) > tiff.size() ||
        static_cast<std::uint64_t>(count) > tiff.size() - static_cast<std::uint64_t>(offset))
        return {};
    return tiff.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(count));
}

} // namespace

PhotoPreview read_embedded_preview(Source& source, std::string_view relative_path, std::uint64_t size,
                                   unsigned min_side)
{
    PhotoPreview preview;
    try {
        const auto image = Exiv2::ImageFactory::open(
            std::make_unique<SourceIo>(source, std::string(relative_path), size));
        if (image) {
            image->readMetadata();
            const auto& exif = image->exifData();
            const auto orientation = exif.findKey(Exiv2::ExifKey("Exif.Image.Orientation"));
            if (orientation != exif.end() && orientation->count() > 0) {
                const auto value = orientation->toInt64();
                if (value >= 1 && value <= 8)
                    preview.orientation = static_cast<unsigned>(value);
            }

            // Les aperçus JPEG, et ceux qu'Exiv2 rend en TIFF autour d'une
            // bande JPEG (DNG) ; essayés du plus petit qui atteint min_side
            // au plus grand, puis, à défaut, du plus grand au plus petit.
            const Exiv2::PreviewManager manager(*image);
            auto properties = manager.getPreviewProperties();
            std::erase_if(properties, [](const Exiv2::PreviewProperties& p) {
                return p.mimeType_ != "image/jpeg" && p.mimeType_ != "image/tiff";
            });
            const auto side = [](const Exiv2::PreviewProperties& p) { return std::max(p.width_, p.height_); };
            std::ranges::sort(properties, {}, side);
            const auto first_large = std::ranges::find_if(properties, [&](const auto& p) { return side(p) >= min_side; });
            std::reverse(properties.begin(), first_large);
            std::rotate(properties.begin(), first_large, properties.end());

            for (const auto& candidate : properties) {
                try {
                    const auto image_preview = manager.getPreviewImage(candidate);
                    const std::span<const std::uint8_t> data(image_preview.pData(), image_preview.size());
                    const auto jpeg = candidate.mimeType_ == "image/tiff" ? jpeg_inside_tiff(data) : data;
                    if (!is_jpeg(jpeg))
                        continue;
                    preview.jpeg.assign(jpeg.begin(), jpeg.end());
                    preview.width = static_cast<unsigned>(image_preview.width());
                    preview.height = static_cast<unsigned>(image_preview.height());
                    break;
                } catch (const Exiv2::Error&) {
                    // Un aperçu abîmé : le suivant.
                }
            }
        }
    } catch (const std::exception&) {
        // Pas de vignette ; la photo se décodera, ou montrera un aperçu neutre.
        preview.jpeg.clear();
    }
    if (preview.jpeg.empty()) {
        std::byte probe{};
        (void)source.read_range(relative_path, 0, std::span(&probe, 1), preview.source_error);
    }
    return preview;
}

} // namespace transfertphoto
