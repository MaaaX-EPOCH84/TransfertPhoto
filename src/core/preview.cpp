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
#include <system_error>
#include <vector>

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

// Où sont les aperçus que les métadonnées désignent par un décalage dans le
// fichier : ceux qu'Exiv2 va chercher dans l'image du fichier, sans dire
// lesquels il a trouvés vides.
struct PreviewKeys {
    const char* offset;
    const char* length;
    // Le début d'un aperçu en une bande n'est un JPEG que si l'image est
    // compressée ainsi.
    const char* compression = nullptr;
    // Ce à partir de quoi compte le décalage, s'il ne part pas du début.
    const char* base = nullptr;
};
constexpr PreviewKeys preview_keys[] = {
    {"Exif.Image.JPEGInterchangeFormat", "Exif.Image.JPEGInterchangeFormatLength"},
    {"Exif.SubImage1.JPEGInterchangeFormat", "Exif.SubImage1.JPEGInterchangeFormatLength"},
    {"Exif.SubImage2.JPEGInterchangeFormat", "Exif.SubImage2.JPEGInterchangeFormatLength"},
    {"Exif.SubImage3.JPEGInterchangeFormat", "Exif.SubImage3.JPEGInterchangeFormatLength"},
    {"Exif.SubImage4.JPEGInterchangeFormat", "Exif.SubImage4.JPEGInterchangeFormatLength"},
    {"Exif.SubThumb1.JPEGInterchangeFormat", "Exif.SubThumb1.JPEGInterchangeFormatLength"},
    {"Exif.Image2.JPEGInterchangeFormat", "Exif.Image2.JPEGInterchangeFormatLength"},
    {"Exif.Image.StripOffsets", "Exif.Image.StripByteCounts", "Exif.Image.Compression"},
    {"Exif.SubImage1.StripOffsets", "Exif.SubImage1.StripByteCounts", "Exif.SubImage1.Compression"},
    {"Exif.SubImage2.StripOffsets", "Exif.SubImage2.StripByteCounts", "Exif.SubImage2.Compression"},
    {"Exif.SubImage3.StripOffsets", "Exif.SubImage3.StripByteCounts", "Exif.SubImage3.Compression"},
    {"Exif.SubImage4.StripOffsets", "Exif.SubImage4.StripByteCounts", "Exif.SubImage4.Compression"},
    {"Exif.SubThumb1.StripOffsets", "Exif.SubThumb1.StripByteCounts", "Exif.SubThumb1.Compression"},
    {"Exif.OlympusCs.PreviewImageStart", "Exif.OlympusCs.PreviewImageLength", nullptr, "Exif.MakerNote.Offset"},
};

// Les aperçus que les notes du fabricant rangent où elles veulent, et qu'Exiv2
// a déjà copiés, peut-être vides, en lisant les métadonnées.
constexpr const char* maker_note_previews[] = {
    "Exif.NikonPreview.JPEGInterchangeFormat", "Exif.Pentax.PreviewOffset",      "Exif.PentaxDng.PreviewOffset",
    "Exif.Minolta.ThumbnailOffset",            "Exif.SonyMinolta.ThumbnailOffset",
    "Exif.SamsungPreview.JPEGInterchangeFormat",
};

std::optional<std::uint64_t> single_value(const Exiv2::ExifData& exif, const char* key)
{
    const auto found = exif.findKey(Exiv2::ExifKey(key));
    if (found == exif.end() || found->count() != 1)
        return std::nullopt;
    const auto value = found->toInt64();
    return value >= 0 ? std::optional(static_cast<std::uint64_t>(value)) : std::nullopt;
}

// De chaque aperçu, de quoi en lire les dimensions ; pas plus, un seul servira.
void load_preview_heads(SourceIo& io, const Exiv2::Image& image)
{
    const auto load_head = [&](std::uint64_t offset, std::uint64_t length) {
        if (offset < io.size())
            (void)io.load(offset, std::min({length, std::uint64_t{SourceIo::block_size}, io.size() - offset}));
    };
    const auto& exif = image.exifData();
    for (const auto& keys : preview_keys) {
        auto offset = single_value(exif, keys.offset);
        const auto length = single_value(exif, keys.length);
        if (!offset || !length)
            continue;
        if (keys.compression != nullptr) {
            const auto compression = single_value(exif, keys.compression);
            if (compression != 6 && compression != 7)
                continue;
        }
        if (keys.base != nullptr)
            *offset += single_value(exif, keys.base).value_or(0);
        load_head(*offset, *length);
    }
    for (const auto& native : image.nativePreviews())
        load_head(native.position_, native.size_);
}

unsigned side_of(const PhotoPreview& preview)
{
    return std::max(preview.width, preview.height);
}

unsigned orientation_of(const Exiv2::ExifData& exif)
{
    const auto value = single_value(exif, "Exif.Image.Orientation");
    return value && *value >= 1 && *value <= 8 ? static_cast<unsigned>(*value) : 1;
}

// Met dans preview l'orientation de la photo, puis l'aperçu choisi parmi ceux
// qu'Exiv2 en connaît, s'il y en a un. Faux si un aperçu a dû être écarté faute
// de savoir le situer dans une image partielle du fichier.
bool choose_preview(SourceIo& io, const Exiv2::Image& image, unsigned min_side, PhotoPreview& preview)
{
    preview = {};
    // D'abord : une photo dont l'aperçu est abîmé se tournera quand même.
    preview.orientation = orientation_of(image.exifData());
    // Un CR3 n'a pas encore eu besoin de l'image du fichier ; ses aperçus, si.
    if (!image.nativePreviews().empty())
        (void)io.mmap();
    if (io.is_partial())
        load_preview_heads(io, image);

    // Les aperçus JPEG, et ceux qu'Exiv2 rend en TIFF autour d'une bande
    // JPEG (DNG) ; essayés du plus petit qui atteint min_side au plus grand,
    // puis, à défaut, du plus grand au plus petit.
    const Exiv2::PreviewManager manager(image);
    auto properties = manager.getPreviewProperties();
    std::erase_if(properties, [](const Exiv2::PreviewProperties& p) {
        return p.mimeType_ != "image/jpeg" && p.mimeType_ != "image/tiff";
    });
    const auto side = [](const Exiv2::PreviewProperties& p) { return std::max(p.width_, p.height_); };
    std::ranges::sort(properties, {}, side);
    const auto first_large = std::ranges::find_if(properties, [&](const auto& p) { return side(p) >= min_side; });
    std::reverse(properties.begin(), first_large);
    std::rotate(properties.begin(), first_large, properties.end());

    bool all_placed = true;
    for (const auto& candidate : properties) {
        try {
            const auto image_preview = manager.getPreviewImage(candidate);
            const std::span<const std::uint8_t> data(image_preview.pData(), image_preview.size());
            auto jpeg = candidate.mimeType_ == "image/tiff" ? jpeg_inside_tiff(data) : data;
            if (!is_jpeg(jpeg)) {
                if (io.is_partial() && candidate.mimeType_ == "image/jpeg")
                    all_placed = false;
                continue;
            }
            if (io.is_partial()) {
                // Un seul est lu en entier, une fois choisi. Introuvable dans
                // le fichier, il est peut-être tronqué : je ne m'y fie pas.
                const auto offset = io.find(jpeg);
                if (!offset) {
                    all_placed = false;
                    continue;
                }
                if (!io.load(*offset, jpeg.size()))
                    continue;
                jpeg = io.bytes(*offset, jpeg.size());
            }
            preview.jpeg.assign(jpeg.begin(), jpeg.end());
            preview.width = static_cast<unsigned>(image_preview.width());
            preview.height = static_cast<unsigned>(image_preview.height());
            break;
        } catch (const Exiv2::Error&) {
            // Un aperçu abîmé : le suivant.
        }
    }
    return all_placed;
}

// L'aperçu d'un RAF : la vignette EXIF de son JPEG si elle est assez grande,
// sinon ce JPEG. Exiv2 le lirait en entier dans les deux cas, et deux fois.
PhotoPreview preview_of_raf(Source& source, std::string_view relative_path, std::uint64_t size, unsigned min_side)
{
    PhotoPreview preview;
    const auto range = SourceIo::jpeg_inside_raf(source, relative_path, size);
    if (!range)
        return preview;
    const auto image = Exiv2::ImageFactory::open(
        std::make_unique<SourceIo>(source, std::string(relative_path), range->start, range->size));
    if (!image)
        return preview;
    image->readMetadata();
    (void)choose_preview(dynamic_cast<SourceIo&>(image->io()), *image, min_side, preview);
    if (preview.jpeg.empty() || side_of(preview) < min_side) {
        const auto whole = [&] {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(range->size));
            std::error_code error;
            const auto file = source.open_file(relative_path);
            const auto count = file->read(range->start, std::as_writable_bytes(std::span(bytes)), error);
            bytes.resize(error || count != bytes.size() ? 0 : count);
            return bytes;
        }();
        if (is_jpeg(whole)) {
            preview.jpeg = whole;
            preview.width = image->pixelWidth();
            preview.height = image->pixelHeight();
        }
    }
    return preview;
}

} // namespace

PhotoPreview read_embedded_preview(Source& source, std::string_view relative_path, std::uint64_t size,
                                   unsigned min_side)
{
    PhotoPreview preview;
    try {
        const auto image = Exiv2::ImageFactory::open(
            std::make_unique<SourceIo>(source, std::string(relative_path), size));
        if (image && image->mimeType() == "image/x-fuji-raf")
            preview = preview_of_raf(source, relative_path, size, min_side);
        if (image && preview.jpeg.empty()) {
            auto& io = dynamic_cast<SourceIo&>(image->io());
            image->readMetadata();
            const bool all_placed = choose_preview(io, *image, min_side, preview);
            // Un aperçu qui manque est peut-être de ceux que je n'ai pas su
            // situer : la photo se lit alors en entier.
            const bool wanting =
                preview.jpeg.empty() || (min_side != largest_preview && side_of(preview) < min_side);
            const auto elsewhere = [&] {
                return !all_placed || std::ranges::any_of(maker_note_previews, [&](const char* key) {
                    return image->exifData().findKey(Exiv2::ExifKey(key)) != image->exifData().end();
                });
            };
            if (wanting && io.is_partial() && elsewhere() && io.load_all()) {
                image->readMetadata();
                (void)choose_preview(io, *image, min_side, preview);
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
