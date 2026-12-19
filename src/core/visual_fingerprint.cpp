#include "core/visual_fingerprint.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>

namespace transfertphoto {
namespace {

constexpr unsigned columns = 9;
constexpr unsigned rows = 8;

// Les pixels de l'image que couvre la case index sur count : au moins un,
// même quand l'image est plus petite que la grille.
struct Span {
    unsigned first;
    unsigned last; // exclu
};

Span span(unsigned index, unsigned count, unsigned length)
{
    const auto first = static_cast<unsigned>(std::uint64_t{index} * length / count);
    const auto last = static_cast<unsigned>(std::uint64_t{index + 1} * length / count);
    return {first, std::max(last, first + 1)};
}

} // namespace

std::optional<std::uint64_t> visual_fingerprint(const RgbImage& image) noexcept
{
    if (image.empty() || image.width == 0 || image.height == 0
        || image.pixels.size() < std::size_t{image.width} * image.height * 3)
        return std::nullopt;

    // Le gris de chaque pixel, pondéré comme la luminance BT.601 (×1000).
    std::array<std::uint64_t, columns * rows> grey{};
    for (unsigned row = 0; row < rows; ++row) {
        const auto ys = span(row, rows, image.height);
        for (unsigned column = 0; column < columns; ++column) {
            const auto xs = span(column, columns, image.width);
            std::uint64_t sum = 0;
            for (unsigned y = ys.first; y < ys.last; ++y) {
                const auto* pixel = image.pixels.data() + (std::size_t{y} * image.width + xs.first) * 3;
                for (unsigned x = xs.first; x < xs.last; ++x, pixel += 3)
                    sum += 299u * pixel[0] + 587u * pixel[1] + 114u * pixel[2];
            }
            // Des cases de tailles inégales se comparent par leur moyenne.
            const std::uint64_t count = std::uint64_t{ys.last - ys.first} * (xs.last - xs.first);
            grey[row * columns + column] = sum / count;
        }
    }

    std::uint64_t bits = 0;
    for (unsigned row = 0; row < rows; ++row)
        for (unsigned column = 0; column + 1 < columns; ++column)
            bits = (bits << 1) | (grey[row * columns + column] < grey[row * columns + column + 1] ? 1u : 0u);
    return bits;
}

unsigned fingerprint_distance(std::uint64_t a, std::uint64_t b) noexcept
{
    return static_cast<unsigned>(std::popcount(a ^ b));
}

} // namespace transfertphoto
