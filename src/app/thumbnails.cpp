#include "thumbnails.hpp"

#include "core/device_reading.hpp"
#include "core/heif_image.hpp"
#include "core/media_format.hpp"
#include "core/patient_source.hpp"
#include "core/preview.hpp"
#include "core/video_frame.hpp"
#include "core/visual_fingerprint.hpp"
#include "core/webp_image.hpp"

#include <wx/log.h>
#include <wx/mstream.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <span>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace transfertphoto::app {
namespace {

// Une vignette intégrée plus petite ne fait pas une vignette nette : même
// seuil que read_embedded_preview() pour les aperçus JPEG.
constexpr unsigned min_embedded_side = 120;

wxBitmapType bitmap_type(MediaFormat format) noexcept
{
    switch (format) {
    case MediaFormat::jpeg:
        return wxBITMAP_TYPE_JPEG;
    case MediaFormat::png:
        return wxBITMAP_TYPE_PNG;
    case MediaFormat::gif:
        return wxBITMAP_TYPE_GIF;
    case MediaFormat::tiff:
        return wxBITMAP_TYPE_TIFF;
    default:
        return wxBITMAP_TYPE_INVALID;
    }
}

// Seul le décodeur JPEG réduit d'emblée, par 2, 4 ou 8, sans tout décoder à
// pleine taille ; les autres décodent tout et wxWidgets réduit ensuite. D'un
// GIF animé ou d'un TIFF à plusieurs pages, la première image.
wxImage decode(std::span<const std::uint8_t> bytes, wxBitmapType type, int max_side = 0)
{
    wxMemoryInputStream stream(bytes.data(), bytes.size());
    wxImage image;
    if (max_side > 0) {
        image.SetOption(wxIMAGE_OPTION_MAX_WIDTH, max_side);
        image.SetOption(wxIMAGE_OPTION_MAX_HEIGHT, max_side);
    }
    // Un fichier qui ne se décode pas se signale dans la grille, pas par
    // une boîte d'erreur : le journal de wxWidgets se tait, pour ce fil seul.
    const wxLogNull quiet;
    if (!image.LoadFile(stream, type))
        return {};
    return image;
}

// Une image décodée par le cœur, en wxImage.
wxImage to_wx_image(const RgbImage& decoded)
{
    if (decoded.empty())
        return {};
    // wxImage prend possession d'un bloc alloué par malloc().
    auto* data = static_cast<unsigned char*>(std::malloc(decoded.pixels.size()));
    if (data == nullptr)
        return {};
    std::memcpy(data, decoded.pixels.data(), decoded.pixels.size());
    return wxImage(static_cast<int>(decoded.width), static_cast<int>(decoded.height), data);
}

// wxWidgets 3.2 ne lit pas le WebP : libwebp le décode, réduit d'emblée,
// transparence déjà posée sur du blanc.
wxImage decode_webp_image(std::span<const std::uint8_t> bytes, int max_side)
{
    return to_wx_image(decode_webp(bytes, static_cast<unsigned>(std::max(0, max_side))));
}

// L'image d'aperçu d'une vidéo, déjà redressée et réduite par le cœur.
wxImage load_video_frame(Source& source, const MediaItem& item, int max_side)
{
    return to_wx_image(read_video_frame(source, item.entry.relative_path, item.entry.size,
                                        static_cast<unsigned>(std::max(0, max_side))));
}

// Le .thm qui accompagne la vidéo, quand il y en a un : un petit JPEG que
// l'appareil a fait lui-même, et qui coûte moins qu'une image à décoder.
wxImage load_thm(Source& source, const MediaItem& item)
{
    // Au-delà, ce n'est pas un aperçu.
    constexpr std::uint64_t max_thm_size = 4 * 1024 * 1024;
    for (const auto& companion : item.companions) {
        if (companion.kind != CompanionKind::thm || companion.entry.size == 0 ||
            companion.entry.size > max_thm_size)
            continue;
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(companion.entry.size));
        std::error_code error;
        const auto read = source.read_range(companion.entry.relative_path, 0,
                                            std::as_writable_bytes(std::span(bytes)), error);
        if (error || read != bytes.size())
            continue;
        if (auto image = decode(bytes, wxBITMAP_TYPE_JPEG, 2 * thumbnail_side); image.IsOk())
            return image;
    }
    return {};
}

// Ni la vignette, gardée en JPEG, ni la vue en grand ne gardent la
// transparence d'un PNG, d'un GIF ou d'un TIFF : elle se pose sur du blanc,
// sans quoi les pixels transparents montreraient la couleur cachée dessous.
void flatten(wxImage& image)
{
    if (image.HasMask() && !image.HasAlpha())
        image.InitAlpha();
    if (!image.HasAlpha())
        return;
    unsigned char* rgb = image.GetData();
    const unsigned char* alpha = image.GetAlpha();
    const auto count = static_cast<std::size_t>(image.GetWidth()) * static_cast<std::size_t>(image.GetHeight());
    for (std::size_t pixel = 0; pixel < count; ++pixel) {
        const unsigned opacity = alpha[pixel];
        for (std::size_t channel = 0; channel < 3; ++channel) {
            auto& value = rgb[pixel * 3 + channel];
            value = static_cast<unsigned char>((value * opacity + 255u * (255u - opacity) + 127u) / 255u);
        }
    }
    image.ClearAlpha();
}

// wxWidgets lit un TIFF par TIFFReadRGBAImageOriented(), à qui il demande
// l'image « en haut à gauche » : libtiff redresse alors les orientations 2 à
// 4, mais de 5 à 8 n'applique que leur retournement, sans la transposition
// (setorientation() de tif_getimage.c). Je défais ce retournement pour
// appliquer l'orientation entière, une seule fois. Rend l'orientation qui
// reste à appliquer.
unsigned undo_libtiff_orientation(wxImage& image, unsigned orientation)
{
    switch (orientation) {
    case 2:
    case 3:
    case 4:
        return 1;
    case 6:
        image = image.Mirror(true);
        return orientation;
    case 7:
        image = image.Rotate180();
        return orientation;
    case 8:
        image = image.Mirror(false);
        return orientation;
    default:
        return orientation;
    }
}

std::vector<std::uint8_t> encode(const wxImage& image)
{
    wxImage copy = image;
    copy.SetOption(wxIMAGE_OPTION_QUALITY, 85);
    wxMemoryOutputStream stream;
    if (!copy.SaveFile(stream, wxBITMAP_TYPE_JPEG))
        return {};
    std::vector<std::uint8_t> bytes(stream.GetSize());
    stream.CopyTo(bytes.data(), bytes.size());
    return bytes;
}

wxImage fitted(const wxImage& image)
{
    const int width = image.GetWidth();
    const int height = image.GetHeight();
    if (width <= thumbnail_side && height <= thumbnail_side)
        return image;
    const double scale = static_cast<double>(thumbnail_side) / std::max(width, height);
    return image.Scale(std::max(1, static_cast<int>(width * scale)), std::max(1, static_cast<int>(height * scale)),
                       wxIMAGE_QUALITY_HIGH);
}

// Réduit l'image pour qu'elle tienne dans max_side, sans l'agrandir.
void shrink(wxImage& image, int max_side)
{
    const int width = image.GetWidth();
    const int height = image.GetHeight();
    if (max_side > 0 && std::max(width, height) > max_side) {
        const double scale = static_cast<double>(max_side) / std::max(width, height);
        image.Rescale(std::max(1, static_cast<int>(width * scale)), std::max(1, static_cast<int>(height * scale)),
                      wxIMAGE_QUALITY_HIGH);
    }
}

} // namespace

wxImage oriented(const wxImage& image, unsigned orientation)
{
    switch (orientation) {
    case 2:
        return image.Mirror(true);
    case 3:
        return image.Rotate180();
    case 4:
        return image.Mirror(false);
    case 5:
        return image.Rotate90(true).Mirror(true);
    case 6:
        return image.Rotate90(true);
    case 7:
        return image.Rotate90(false).Mirror(true);
    case 8:
        return image.Rotate90(false);
    default:
        return image;
    }
}

bool is_decodable_still(MediaFormat format) noexcept
{
    return format == MediaFormat::webp || format == MediaFormat::heif || bitmap_type(format) != wxBITMAP_TYPE_INVALID;
}

wxImage load_still(Source& source, const MediaItem& item, unsigned orientation, int max_side)
{
    if (!is_decodable_still(item.format))
        return {};
    const auto& entry = item.entry;
    // libheif lit par la source, sans tout charger, et tourne l'image
    // lui-même : l'orientation EXIF ne s'y ajoute pas.
    if (item.format == MediaFormat::heif)
        return to_wx_image(
            decode_heif(source, entry.relative_path, entry.size, static_cast<unsigned>(std::max(0, max_side))));
    std::vector<std::uint8_t> whole(static_cast<std::size_t>(entry.size));
    std::error_code error;
    const auto read = source.read_range(entry.relative_path, 0, std::as_writable_bytes(std::span(whole)), error);
    if (error || read != whole.size())
        return {};
    auto image = item.format == MediaFormat::webp ? decode_webp_image(whole, max_side)
                                                  : decode(whole, bitmap_type(item.format), max_side);
    if (!image.IsOk())
        return {};
    flatten(image);
    if (item.format == MediaFormat::tiff)
        orientation = undo_libtiff_orientation(image, orientation);
    image = oriented(image, orientation);

    // La réduction du décodeur s'est faite avant de tourner : elle a pu
    // laisser l'image un peu plus grande que demandé.
    shrink(image, max_side);
    return image;
}

bool has_large_view(MediaFormat format) noexcept
{
    return is_decodable_still(format) || is_raw(format) || kind_of(format) == MediaKind::video;
}

namespace {

// Ces formats se décodent toujours en entier, et Exiv2 parcourt déjà tout un
// PNG pour en trouver l'EXIF : une seule lecture pour les deux.
bool always_read_whole(MediaFormat format) noexcept
{
    return format == MediaFormat::png || format == MediaFormat::gif || format == MediaFormat::webp;
}

} // namespace

wxImage load_large_view(Source& original, const MediaItem& item, int max_side)
{
    const auto& entry = item.entry;
    KeptFileSource source(original, entry.relative_path);
    if (always_read_whole(item.format))
        source.keep_whole(entry.size);
    // D'une vidéo, la même image que sa vignette, en grand ; pas le .thm,
    // trop petit.
    if (kind_of(item.format) == MediaKind::video)
        return load_video_frame(source, item, max_side);
    if (is_raw(item.format)) {
        const auto preview = read_embedded_preview(source, entry.relative_path, entry.size, largest_preview);
        if (preview.jpeg.empty())
            return {};
        auto image = decode(preview.jpeg, wxBITMAP_TYPE_JPEG, max_side);
        if (!image.IsOk())
            return {};
        image = oriented(image, preview.orientation);
        shrink(image, max_side);
        return image;
    }
    if (!is_decodable_still(item.format))
        return {};
    if (item.format == MediaFormat::heif)
        return load_still(source, item, 1, max_side);
    // L'orientation se lit avec la vignette intégrée, par Exiv2.
    const auto orientation = read_embedded_preview(source, entry.relative_path, entry.size).orientation;
    return load_still(source, item, orientation, max_side);
}

namespace {

// L'empreinte de l'image d'une vignette : RGB sans transparence, la
// transparence éventuelle étant déjà posée sur du blanc.
std::optional<std::uint64_t> fingerprint_of(const wxImage& image)
{
    if (!image.IsOk())
        return std::nullopt;
    RgbImage rgb;
    rgb.width = static_cast<unsigned>(image.GetWidth());
    rgb.height = static_cast<unsigned>(image.GetHeight());
    const unsigned char* data = image.GetData();
    rgb.pixels.assign(data, data + static_cast<std::size_t>(rgb.width) * rgb.height * 3);
    return visual_fingerprint(rgb);
}

// La vignette encodée, et son empreinte si on la demande.
Thumbnail finished(const wxImage& image, bool with_fingerprint)
{
    Thumbnail thumbnail;
    thumbnail.jpeg = encode(image);
    if (with_fingerprint)
        thumbnail.fingerprint = fingerprint_of(image);
    return thumbnail;
}

Thumbnail prepare(Source& original, const MediaItem& item, bool with_fingerprint)
{
    KeptFileSource source(original, item.entry.relative_path);
    if (always_read_whole(item.format))
        source.keep_whole(item.entry.size);
    if (kind_of(item.format) == MediaKind::video) {
        // Le .thm d'abord, s'il se lit ; sinon une image de la vidéo. Une
        // vidéo n'entre dans aucune série : pas d'empreinte.
        auto image = load_thm(source, item);
        if (!image.IsOk())
            image = load_video_frame(source, item, 2 * thumbnail_side);
        if (!image.IsOk())
            return {};
        return finished(fitted(image), false);
    }
    if (item.format == MediaFormat::heif) {
        // La vignette intégrée à l'image principale d'abord, si elle est
        // assez grande ; sinon toute l'image, décodée puis réduite.
        const auto& entry = item.entry;
        const auto image =
            to_wx_image(decode_heif(source, entry.relative_path, entry.size, 2 * thumbnail_side, min_embedded_side));
        if (!image.IsOk())
            return {};
        return finished(fitted(image), with_fingerprint);
    }
    const bool raw = is_raw(item.format);
    if (!raw && !is_decodable_still(item.format))
        return {};
    const auto& entry = item.entry;
    auto preview = read_embedded_preview(source, entry.relative_path, entry.size);

    if (!preview.jpeg.empty()) {
        if (preview.orientation == 1 && std::max(preview.width, preview.height) <= thumbnail_side) {
            // La vignette intégrée sert telle quelle ; l'empreinte demande
            // tout de même de la décoder, ce qui coûte peu à cette taille.
            Thumbnail thumbnail;
            if (with_fingerprint)
                thumbnail.fingerprint = fingerprint_of(decode(preview.jpeg, wxBITMAP_TYPE_JPEG));
            thumbnail.jpeg = std::move(preview.jpeg);
            return thumbnail;
        }
        // Le plus petit aperçu d'un RAW peut être grand (celui d'un RAF) :
        // décodé d'emblée réduit.
        const auto image = decode(preview.jpeg, wxBITMAP_TYPE_JPEG, 2 * thumbnail_side);
        if (image.IsOk())
            return finished(fitted(oriented(image, preview.orientation)), with_fingerprint);
    }
    // Un RAW sans aperçu ne se développe pas : il garde l'aperçu neutre.
    if (raw)
        return {};

    // Pas de vignette intégrée : la photo elle-même, décodée à taille réduite.
    const auto image = load_still(source, item, preview.orientation, 2 * thumbnail_side);
    if (!image.IsOk())
        return {};
    return finished(fitted(image), with_fingerprint);
}

} // namespace

std::vector<std::uint8_t> make_thumbnail(Source& source, const MediaItem& item)
{
    return prepare(source, item, false).jpeg;
}

Thumbnail make_thumbnail_and_fingerprint(Source& source, const MediaItem& item)
{
    return prepare(source, item, true);
}

void lower_current_thread_priority() noexcept
{
#if defined(_WIN32)
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
    ::pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
    // Sous Linux, la gentillesse se règle fil par fil.
    ::setpriority(PRIO_PROCESS, static_cast<id_t>(::syscall(SYS_gettid)), 10);
#endif
}

ThumbnailLoader::ThumbnailLoader(Source& source, const Inventory& inventory, Ready ready,
                                 std::function<void(bool)> on_waiting)
    : source_(source), inventory_(inventory), ready_(std::move(ready)), on_waiting_(std::move(on_waiting)),
      worker_([this](std::stop_token stop) { run(stop); })
{
}

ThumbnailLoader::~ThumbnailLoader()
{
    worker_.request_stop();
    wake_.notify_all();
}

void ThumbnailLoader::pause(bool paused)
{
    {
        const std::lock_guard lock(mutex_);
        paused_ = paused;
    }
    wake_.notify_all();
}

void ThumbnailLoader::wait_idle(std::stop_token stop)
{
    std::unique_lock lock(mutex_);
    (void)wake_.wait_for(lock, stop, std::chrono::seconds(5), [this] { return !busy_; });
}

void ThumbnailLoader::run(std::stop_token stop)
{
    lower_current_thread_priority();
    std::optional<PatientSource> patient;
    Source& source = on_waiting_ ? patient.emplace(source_, stop, on_waiting_) : source_;
    for (std::size_t index = 0; index < inventory_.media.size(); ++index) {
        {
            std::unique_lock lock(mutex_);
            busy_ = false;
            wake_.notify_all();
            wake_.wait(lock, stop, [this] { return !paused_; });
            busy_ = true;
        }
        if (stop.stop_requested())
            return;
        auto thumbnail = make_thumbnail_and_fingerprint(source, inventory_.media[index]);
        if (!thumbnail.jpeg.empty() || thumbnail.fingerprint)
            ready_(index, std::move(thumbnail));
    }
    const std::lock_guard lock(mutex_);
    busy_ = false;
    wake_.notify_all();
}

} // namespace transfertphoto::app
