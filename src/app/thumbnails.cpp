#include "thumbnails.hpp"

#include "core/media_format.hpp"
#include "core/preview.hpp"

#include <wx/log.h>
#include <wx/mstream.h>

#include <algorithm>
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

wxImage decode(const std::vector<std::uint8_t>& jpeg, int max_side = 0)
{
    wxMemoryInputStream stream(jpeg.data(), jpeg.size());
    wxImage image;
    if (max_side > 0) {
        // Le décodeur JPEG réduit d'emblée, sans tout décoder à pleine taille.
        image.SetOption(wxIMAGE_OPTION_MAX_WIDTH, max_side);
        image.SetOption(wxIMAGE_OPTION_MAX_HEIGHT, max_side);
    }
    // Un fichier qui n'est pas un JPEG se signale dans la grille, pas par
    // une boîte d'erreur : le journal de wxWidgets se tait, pour ce fil seul.
    const wxLogNull quiet;
    if (!image.LoadFile(stream, wxBITMAP_TYPE_JPEG))
        return {};
    return image;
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

std::vector<std::uint8_t> make_thumbnail(Source& source, const MediaItem& item)
{
    if (item.format != MediaFormat::jpeg)
        return {};
    const auto& entry = item.entry;
    const auto preview = read_embedded_preview(source, entry.relative_path, entry.size);

    if (!preview.jpeg.empty()) {
        if (preview.orientation == 1 && std::max(preview.width, preview.height) <= thumbnail_side)
            return preview.jpeg;
        const auto image = decode(preview.jpeg);
        if (image.IsOk())
            return encode(fitted(oriented(image, preview.orientation)));
    }

    // Pas de vignette intégrée : la photo elle-même, décodée à taille réduite.
    std::vector<std::uint8_t> whole(static_cast<std::size_t>(entry.size));
    std::error_code error;
    const auto read = source.read_range(entry.relative_path, 0, std::as_writable_bytes(std::span(whole)), error);
    if (error || read != whole.size())
        return {};
    const auto image = decode(whole, 2 * thumbnail_side);
    if (!image.IsOk())
        return {};
    return encode(fitted(oriented(image, preview.orientation)));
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

ThumbnailLoader::ThumbnailLoader(Source& source, const Inventory& inventory, Ready ready)
    : source_(source), inventory_(inventory), ready_(std::move(ready)),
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

void ThumbnailLoader::run(std::stop_token stop)
{
    lower_current_thread_priority();
    for (std::size_t index = 0; index < inventory_.media.size(); ++index) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [this] { return !paused_; });
        }
        if (stop.stop_requested())
            return;
        auto jpeg = make_thumbnail(source_, inventory_.media[index]);
        if (!jpeg.empty())
            ready_(index, std::move(jpeg));
    }
}

} // namespace transfertphoto::app
