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

            // Les seules vignettes JPEG, de la plus petite à la plus grande.
            const Exiv2::PreviewManager manager(*image);
            auto properties = manager.getPreviewProperties();
            std::erase_if(properties, [](const Exiv2::PreviewProperties& p) { return p.mimeType_ != "image/jpeg"; });
            const auto side = [](const Exiv2::PreviewProperties& p) { return std::max(p.width_, p.height_); };
            std::ranges::sort(properties, {}, side);
            const auto chosen = std::ranges::find_if(properties, [&](const auto& p) { return side(p) >= min_side; });
            const Exiv2::PreviewProperties* best =
                chosen != properties.end() ? &*chosen : properties.empty() ? nullptr : &properties.back();
            if (best != nullptr) {
                const auto image_preview = manager.getPreviewImage(*best);
                const auto* data = image_preview.pData();
                preview.jpeg.assign(data, data + image_preview.size());
                preview.width = static_cast<unsigned>(image_preview.width());
                preview.height = static_cast<unsigned>(image_preview.height());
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
