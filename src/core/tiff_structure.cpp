#include "core/tiff_structure.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace transfertphoto {
namespace {

constexpr std::uint16_t tag_jpeg_offset = 0x0201;
constexpr std::uint16_t tag_jpeg_length = 0x0202;
constexpr std::uint16_t tag_sub_ifds = 0x014A;
constexpr std::uint16_t tag_exif_ifd = 0x8769;

constexpr std::uint16_t type_long = 4;
constexpr std::uint16_t type_ifd = 13;

// Un fichier abîmé peut enchaîner les répertoires sans fin.
constexpr std::size_t max_directories = 64;

// La taille d'un élément, par type TIFF ; zéro pour un type inconnu.
std::uint64_t element_size(std::uint16_t type)
{
    static constexpr std::array<std::uint8_t, 14> sizes{0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
    return type < sizes.size() ? sizes[type] : 0;
}

struct ByteOrder {
    bool little = true;

    std::uint16_t u16(const std::uint8_t* p) const
    {
        return static_cast<std::uint16_t>(little ? p[0] | p[1] << 8 : p[0] << 8 | p[1]);
    }
    std::uint32_t u32(const std::uint8_t* p) const
    {
        const std::uint32_t first = u16(p);
        const std::uint32_t second = u16(p + 2);
        return little ? first | second << 16 : first << 16 | second;
    }
};

// Le mot magique : TIFF, ORF (« RO », « RS ») ou RW2 (« U »).
std::optional<ByteOrder> read_byte_order(const std::uint8_t* head)
{
    ByteOrder order;
    if (head[0] == 'I' && head[1] == 'I')
        order.little = true;
    else if (head[0] == 'M' && head[1] == 'M')
        order.little = false;
    else
        return std::nullopt;
    const auto magic = order.u16(head + 2);
    if (magic != 0x002A && magic != 0x4F52 && magic != 0x5352 && magic != 0x0055)
        return std::nullopt;
    return order;
}

} // namespace

bool load_tiff_structure(std::uint64_t file_size, const TiffLoad& load)
{
    if (file_size < 8)
        return false;
    const auto* head = load(0, 8);
    if (head == nullptr)
        return false;
    const auto order = read_byte_order(head);
    if (!order)
        return false;

    struct Directory {
        std::uint32_t offset;
        // Dans la chaîne qui part de l'en-tête : c'est là, après le premier,
        // qu'est la vignette EXIF.
        bool chained;
    };
    std::vector<Directory> pending{{order->u32(head + 4), true}};
    std::set<std::uint32_t> seen;
    bool any = false;

    while (!pending.empty() && seen.size() < max_directories) {
        const auto directory = pending.back();
        pending.pop_back();
        if (directory.offset == 0 || std::uint64_t{directory.offset} + 2 > file_size
            || !seen.insert(directory.offset).second)
            continue;
        const auto* start = load(directory.offset, 2);
        if (start == nullptr)
            return false;
        const std::uint64_t count = order->u16(start);
        const std::uint64_t length = 2 + count * 12;
        if (directory.offset + length > file_size)
            continue;
        start = load(directory.offset, length + 4);
        if (start == nullptr)
            return false;
        any = true;

        std::uint32_t jpeg_offset = 0;
        std::uint32_t jpeg_length = 0;
        for (std::uint64_t i = 0; i < count; ++i) {
            const auto* entry = start + 2 + i * 12;
            const auto tag = order->u16(entry);
            const auto type = order->u16(entry + 2);
            const std::uint64_t elements = order->u32(entry + 4);
            const auto value = order->u32(entry + 8);
            const auto bytes = elements * element_size(type);

            const std::uint8_t* data = entry + 8;
            if (bytes > 4) {
                data = value < file_size ? load(value, std::min(bytes, tiff_value_limit)) : nullptr;
            }
            if (tag == tag_jpeg_offset)
                jpeg_offset = value;
            else if (tag == tag_jpeg_length)
                jpeg_length = value;
            else if (tag == tag_exif_ifd && elements == 1)
                pending.push_back({value, false});
            else if (tag == tag_sub_ifds && data != nullptr && (type == type_long || type == type_ifd)) {
                const auto available = value < file_size && bytes > 4 ? (file_size - value) / 4 : 1;
                const auto listed = std::min({elements, available, std::uint64_t{max_directories}});
                for (std::uint64_t k = 0; k < listed; ++k)
                    pending.push_back({order->u32(data + 4 * k), false});
            }
        }
        if (directory.chained) {
            if (jpeg_offset > 0 && jpeg_length > 0 && jpeg_offset < file_size)
                (void)load(jpeg_offset, std::min<std::uint64_t>(jpeg_length, tiff_value_limit));
            if (directory.offset + length + 4 <= file_size)
                pending.push_back({order->u32(start + length), true});
        }
    }
    return any;
}

} // namespace transfertphoto
