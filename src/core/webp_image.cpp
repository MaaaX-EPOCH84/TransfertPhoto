#include "webp_image.hpp"

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <new>

namespace transfertphoto {
namespace {

// La toile d'un WebP animé est décodée en entier, quatre octets par pixel :
// au-delà, il garde l'aperçu neutre plutôt que d'emporter 1 Gio de mémoire
// (le format va jusqu'à 16383 pixels de côté).
constexpr std::uint64_t max_canvas_pixels = 64ull * 1024 * 1024;

struct Size {
    unsigned width;
    unsigned height;
};

Size fitted_size(unsigned width, unsigned height, unsigned max_side) noexcept
{
    if (max_side == 0 || std::max(width, height) <= max_side)
        return {width, height};
    const auto scaled = [&](unsigned side, unsigned other) {
        const auto value = (static_cast<std::uint64_t>(side) * max_side + other / 2) / other;
        return static_cast<unsigned>(std::max<std::uint64_t>(1, value));
    };
    if (width >= height)
        return {max_side, scaled(height, width)};
    return {scaled(width, height), max_side};
}

// Des pixels rouge, vert, bleu, alpha, les couleurs prémultipliées par
// l'alpha (MODE_rgbA) : posés sur du blanc, chaque couleur prend ce que
// l'alpha laisse passer de blanc, c + (255 - a).
RgbImage on_white(const std::uint8_t* rgba, Size size, std::size_t stride)
{
    RgbImage image{size.width, size.height, {}};
    image.pixels.resize(static_cast<std::size_t>(size.width) * size.height * 3);
    auto* out = image.pixels.data();
    for (unsigned y = 0; y < size.height; ++y) {
        const auto* row = rgba + y * stride;
        for (unsigned x = 0; x < size.width; ++x) {
            const auto* pixel = row + std::size_t{x} * 4;
            const unsigned transparency = 255u - pixel[3];
            for (std::size_t channel = 0; channel < 3; ++channel)
                *out++ = static_cast<std::uint8_t>(std::min(255u, pixel[channel] + transparency));
        }
    }
    return image;
}

// Réduction par moyenne des pixels que couvre chaque pixel d'arrivée ; sur
// des couleurs prémultipliées, la transparence se moyenne juste.
std::vector<std::uint8_t> reduced(const std::uint8_t* rgba, Size from, Size to)
{
    std::vector<std::uint8_t> out(static_cast<std::size_t>(to.width) * to.height * 4);
    auto* target = out.data();
    for (unsigned ty = 0; ty < to.height; ++ty) {
        const auto y0 = static_cast<unsigned>(std::uint64_t{ty} * from.height / to.height);
        const auto y1 =
            std::max(y0 + 1, static_cast<unsigned>(std::uint64_t{ty + 1} * from.height / to.height));
        for (unsigned tx = 0; tx < to.width; ++tx) {
            const auto x0 = static_cast<unsigned>(std::uint64_t{tx} * from.width / to.width);
            const auto x1 =
                std::max(x0 + 1, static_cast<unsigned>(std::uint64_t{tx + 1} * from.width / to.width));
            std::uint64_t sums[4] = {};
            for (unsigned y = y0; y < y1; ++y) {
                const auto* pixel = rgba + (std::size_t{y} * from.width + x0) * 4;
                for (unsigned x = x0; x < x1; ++x, pixel += 4)
                    for (std::size_t channel = 0; channel < 4; ++channel)
                        sums[channel] += pixel[channel];
            }
            const std::uint64_t count = std::uint64_t{y1 - y0} * (x1 - x0);
            for (const auto sum : sums)
                *target++ = static_cast<std::uint8_t>((sum + count / 2) / count);
        }
    }
    return out;
}

struct DecodedBuffer {
    WebPDecBuffer* buffer;
    ~DecodedBuffer() { WebPFreeDecBuffer(buffer); }
};

RgbImage decode_still(std::span<const std::uint8_t> bytes, const WebPBitstreamFeatures& features, unsigned max_side)
{
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
        return {};
    config.output.colorspace = MODE_rgbA;
    const auto size = fitted_size(static_cast<unsigned>(features.width), static_cast<unsigned>(features.height),
                                  max_side);
    if (size.width != static_cast<unsigned>(features.width) || size.height != static_cast<unsigned>(features.height)) {
        config.options.use_scaling = 1;
        config.options.scaled_width = static_cast<int>(size.width);
        config.options.scaled_height = static_cast<int>(size.height);
    }
    const DecodedBuffer guard{&config.output};
    if (WebPDecode(bytes.data(), bytes.size(), &config) != VP8_STATUS_OK)
        return {};
    const auto& rgba = config.output.u.RGBA;
    return on_white(rgba.rgba,
                    {static_cast<unsigned>(config.output.width), static_cast<unsigned>(config.output.height)},
                    static_cast<std::size_t>(rgba.stride));
}

struct AnimDecoderDelete {
    void operator()(WebPAnimDecoder* decoder) const noexcept { WebPAnimDecoderDelete(decoder); }
};

RgbImage decode_first_frame(std::span<const std::uint8_t> bytes, const WebPBitstreamFeatures& features,
                            unsigned max_side)
{
    // Pour un WebP animé, les dimensions annoncées sont celles de la toile.
    const Size canvas{static_cast<unsigned>(features.width), static_cast<unsigned>(features.height)};
    if (std::uint64_t{canvas.width} * canvas.height > max_canvas_pixels)
        return {};
    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options))
        return {};
    options.color_mode = MODE_rgbA;
    options.use_threads = 0;
    const WebPData data{bytes.data(), bytes.size()};
    const std::unique_ptr<WebPAnimDecoder, AnimDecoderDelete> decoder(WebPAnimDecoderNew(&data, &options));
    if (!decoder)
        return {};
    WebPAnimInfo info;
    if (!WebPAnimDecoderGetInfo(decoder.get(), &info) || info.canvas_width != canvas.width ||
        info.canvas_height != canvas.height)
        return {};
    std::uint8_t* frame = nullptr;
    int timestamp = 0;
    if (!WebPAnimDecoderGetNext(decoder.get(), &frame, &timestamp) || frame == nullptr)
        return {};
    const auto size = fitted_size(canvas.width, canvas.height, max_side);
    if (size.width == canvas.width && size.height == canvas.height)
        return on_white(frame, canvas, std::size_t{canvas.width} * 4);
    const auto small = reduced(frame, canvas, size);
    return on_white(small.data(), size, std::size_t{size.width} * 4);
}

} // namespace

RgbImage decode_webp(std::span<const std::uint8_t> bytes, unsigned max_side) noexcept
{
    try {
        WebPBitstreamFeatures features;
        if (bytes.empty() || WebPGetFeatures(bytes.data(), bytes.size(), &features) != VP8_STATUS_OK ||
            features.width <= 0 || features.height <= 0)
            return {};
        if (features.has_animation)
            return decode_first_frame(bytes, features, max_side);
        return decode_still(bytes, features, max_side);
    } catch (const std::bad_alloc&) {
        return {};
    }
}

} // namespace transfertphoto
