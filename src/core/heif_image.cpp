#include "core/heif_image.hpp"

#include <libheif/heif.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace transfertphoto {
namespace {

// La lecture passe par la source, par plages, avec retour en arrière.
struct Reader {
    Source& source;
    std::string path;
    std::uint64_t size;
    std::stop_token stop;
    std::int64_t position = 0;

    static std::int64_t get_position(void* userdata) { return static_cast<Reader*>(userdata)->position; }

    // 0 si tout ce qui est demandé a été lu.
    static int read(void* data, std::size_t count, void* userdata)
    {
        auto& self = *static_cast<Reader*>(userdata);
        if (self.stop.stop_requested() || self.position < 0)
            return 1;
        auto buffer = std::span(static_cast<std::byte*>(data), count);
        while (!buffer.empty()) {
            std::error_code error;
            const auto got = self.source.read_range(self.path, static_cast<std::uint64_t>(self.position), buffer, error);
            if (error || got == 0)
                return 1;
            self.position += static_cast<std::int64_t>(got);
            buffer = buffer.subspan(got);
        }
        return 0;
    }

    static int seek(std::int64_t position, void* userdata)
    {
        if (position < 0)
            return 1;
        static_cast<Reader*>(userdata)->position = position;
        return 0;
    }

    // Le fichier est déjà là en entier : il ne grandira pas.
    static heif_reader_grow_status wait_for_file_size(std::int64_t target, void* userdata)
    {
        const auto& self = *static_cast<Reader*>(userdata);
        return target >= 0 && static_cast<std::uint64_t>(target) <= self.size ? heif_reader_grow_status_size_reached
                                                                              : heif_reader_grow_status_size_beyond_eof;
    }

    static int cancelled(void* userdata) { return static_cast<Reader*>(userdata)->stop.stop_requested() ? 1 : 0; }
};

struct ContextFree {
    void operator()(heif_context* context) const noexcept { heif_context_free(context); }
};
struct HandleRelease {
    void operator()(heif_image_handle* handle) const noexcept { heif_image_handle_release(handle); }
};
struct ImageRelease {
    void operator()(heif_image* image) const noexcept { heif_image_release(image); }
};
struct OptionsFree {
    void operator()(heif_decoding_options* options) const noexcept { heif_decoding_options_free(options); }
};

using ContextPtr = std::unique_ptr<heif_context, ContextFree>;
using HandlePtr = std::unique_ptr<heif_image_handle, HandleRelease>;
using ImagePtr = std::unique_ptr<heif_image, ImageRelease>;
using OptionsPtr = std::unique_ptr<heif_decoding_options, OptionsFree>;

// Une fois pour toutes : libheif y enregistre ses décodeurs. Jamais
// heif_deinit(), d'autres fils peuvent décoder jusqu'à la fin.
void init_libheif()
{
    static std::once_flag once;
    std::call_once(once, [] { heif_init(nullptr); });
}

// La plus petite vignette dont le grand côté atteint min_side, ou rien.
HandlePtr thumbnail_of(const heif_image_handle& image, unsigned min_side)
{
    const int count = heif_image_handle_get_number_of_thumbnails(&image);
    if (count <= 0)
        return {};
    std::vector<heif_item_id> ids(static_cast<std::size_t>(count));
    const int listed = heif_image_handle_get_list_of_thumbnail_IDs(&image, ids.data(), count);
    HandlePtr best;
    int best_side = 0;
    for (int i = 0; i < listed; ++i) {
        heif_image_handle* thumbnail = nullptr;
        if (heif_image_handle_get_thumbnail(&image, ids[static_cast<std::size_t>(i)], &thumbnail).code != heif_error_Ok)
            continue;
        HandlePtr candidate(thumbnail);
        const int side = std::max(heif_image_handle_get_width(thumbnail), heif_image_handle_get_height(thumbnail));
        if (side >= static_cast<int>(min_side) && (!best || side < best_side)) {
            best = std::move(candidate);
            best_side = side;
        }
    }
    return best;
}

RgbImage decode(const heif_image_handle& handle, Reader& reader)
{
    const OptionsPtr options(heif_decoding_options_alloc());
    if (!options)
        return {};
    options->convert_hdr_to_8bit = 1;
    options->progress_user_data = &reader;
    options->cancel_decoding = &Reader::cancelled;

    const bool alpha = heif_image_handle_has_alpha_channel(&handle) != 0;
    heif_image* decoded = nullptr;
    if (heif_decode_image(&handle, &decoded, heif_colorspace_RGB,
                          alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB, options.get())
            .code != heif_error_Ok)
        return {};
    const ImagePtr image(decoded);
    const int width = heif_image_get_width(decoded, heif_channel_interleaved);
    const int height = heif_image_get_height(decoded, heif_channel_interleaved);
    std::size_t stride = 0;
    const std::uint8_t* plane = heif_image_get_plane_readonly2(decoded, heif_channel_interleaved, &stride);
    if (plane == nullptr || width <= 0 || height <= 0)
        return {};

    RgbImage out{static_cast<unsigned>(width), static_cast<unsigned>(height), {}};
    out.pixels.resize(std::size_t{out.width} * out.height * 3);
    auto* target = out.pixels.data();
    const std::size_t step = alpha ? 4 : 3;
    for (unsigned y = 0; y < out.height; ++y) {
        const auto* pixel = plane + y * stride;
        for (unsigned x = 0; x < out.width; ++x, pixel += step) {
            // Les couleurs ne sont pas prémultipliées : chacune laisse passer
            // du blanc à proportion de la transparence.
            const unsigned opacity = alpha ? pixel[3] : 255u;
            for (std::size_t channel = 0; channel < 3; ++channel)
                *target++ = static_cast<std::uint8_t>((pixel[channel] * opacity + 255u * (255u - opacity) + 127u) / 255u);
        }
    }
    return out;
}

RgbImage read_heif(Source& source, std::string_view relative_path, std::uint64_t size, unsigned max_side,
                   unsigned min_thumbnail_side, std::stop_token stop)
{
    init_libheif();
    Reader state{source, std::string(relative_path), size, std::move(stop)};
    heif_reader reader{};
    reader.reader_api_version = 1;
    reader.get_position = &Reader::get_position;
    reader.read = &Reader::read;
    reader.seek = &Reader::seek;
    reader.wait_for_file_size = &Reader::wait_for_file_size;

    const ContextPtr context(heif_context_alloc());
    if (!context || heif_context_read_from_reader(context.get(), &reader, &state, nullptr).code != heif_error_Ok)
        return {};
    heif_image_handle* primary = nullptr;
    if (heif_context_get_primary_image_handle(context.get(), &primary).code != heif_error_Ok)
        return {};
    const HandlePtr image(primary);

    if (min_thumbnail_side > 0) {
        if (const auto thumbnail = thumbnail_of(*image, min_thumbnail_side)) {
            // Une vignette illisible n'empêche pas l'image entière.
            if (auto decoded = decode(*thumbnail, state); !decoded.empty())
                return shrink_to_fit(std::move(decoded), max_side);
        }
    }
    auto decoded = decode(*image, state);
    if (decoded.empty() || state.stop.stop_requested())
        return {};
    return shrink_to_fit(std::move(decoded), max_side);
}

} // namespace

RgbImage decode_heif(Source& source, std::string_view relative_path, std::uint64_t size, unsigned max_side,
                     unsigned min_thumbnail_side, std::stop_token stop) noexcept
{
    try {
        return read_heif(source, relative_path, size, max_side, min_thumbnail_side, std::move(stop));
    } catch (...) {
        // Une allocation refusée : l'aperçu neutre reste.
        return {};
    }
}

} // namespace transfertphoto
