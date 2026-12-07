#pragma once

// Des RAW fabriqués octet par octet : la structure que lit Exiv2 et les
// aperçus JPEG qu'elle porte, sans aucune donnée de capteur. Aucun vrai RAW
// d'appareil ici.

#include "exif_samples.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace test_support {

// La vignette de 160 × 120 dont le marqueur SOF annonce d'autres
// dimensions : Exiv2 ne lit que lui pour mesurer un aperçu, et le contenu
// se reconnaît octet par octet.
inline std::vector<std::uint8_t> jpeg_sized(unsigned width, unsigned height)
{
    auto jpeg = sample_thumbnail();
    for (std::size_t i = 0; i + 8 < jpeg.size(); ++i) {
        if (jpeg[i] == 0xFF && jpeg[i + 1] == 0xC0) {
            jpeg[i + 5] = static_cast<std::uint8_t>(height >> 8);
            jpeg[i + 6] = static_cast<std::uint8_t>(height & 0xFF);
            jpeg[i + 7] = static_cast<std::uint8_t>(width >> 8);
            jpeg[i + 8] = static_cast<std::uint8_t>(width & 0xFF);
            return jpeg;
        }
    }
    throw std::logic_error("vignette sans SOF");
}

// Un JPEG complet qui porte un EXIF : le bloc APP1 de jpeg_with_tiff()
// glissé derrière le SOI d'un JPEG mesuré.
inline std::vector<std::uint8_t> jpeg_sized_with_tiff(unsigned width, unsigned height,
                                                      const std::vector<std::uint8_t>& tiff)
{
    auto app1 = jpeg_with_tiff(tiff);
    app1.erase(app1.end() - 2, app1.end()); // EOI
    auto jpeg = jpeg_sized(width, height);
    jpeg.insert(jpeg.begin() + 2, app1.begin() + 2, app1.end());
    return jpeg;
}

// Types TIFF.
inline constexpr unsigned tiff_short = 3;
inline constexpr unsigned tiff_long = 4;
inline constexpr unsigned tiff_undefined = 7;

// Une entrée d'IFD : sa valeur tient dans l'entrée (un SHORT ou un LONG),
// ou c'est le décalage d'un bloc déjà posé.
struct IfdEntry {
    unsigned tag;
    unsigned type;
    std::uint32_t count;
    std::uint32_t value;
};

// Un TIFF petit-boutiste construit à l'envers : les blocs d'abord, puis les
// IFD qui les désignent, le premier IFD rattaché à l'en-tête en dernier.
class TiffBuilder {
public:
    // L'en-tête porte le mot magique (0x2A pour un TIFF, 0x4F52 pour un
    // ORF, 0x55 pour un RW2) puis le décalage du premier IFD ; extra suit
    // (« CR\2\0 » et le décalage de l'IFD brut d'un CR2).
    explicit TiffBuilder(unsigned magic = 0x2A, std::vector<std::uint8_t> extra = {})
    {
        bytes_ = {'I', 'I'};
        put16le(bytes_, magic);
        put32le(bytes_, 0);
        bytes_.insert(bytes_.end(), extra.begin(), extra.end());
    }

    std::uint32_t block(std::span<const std::uint8_t> data)
    {
        align();
        const auto offset = static_cast<std::uint32_t>(bytes_.size());
        bytes_.insert(bytes_.end(), data.begin(), data.end());
        return offset;
    }

    // Entrées à donner dans l'ordre croissant des balises.
    std::uint32_t ifd(const std::vector<IfdEntry>& entries, std::uint32_t next = 0)
    {
        align();
        const auto offset = static_cast<std::uint32_t>(bytes_.size());
        put16le(bytes_, static_cast<unsigned>(entries.size()));
        for (const auto& entry : entries) {
            put16le(bytes_, entry.tag);
            put16le(bytes_, entry.type);
            put32le(bytes_, entry.count);
            put32le(bytes_, entry.value); // un SHORT se range dans les deux premiers octets
        }
        put32le(bytes_, next);
        return offset;
    }

    std::vector<std::uint8_t> finish(std::uint32_t first_ifd)
    {
        auto bytes = bytes_;
        for (int i = 0; i < 4; ++i)
            bytes[4 + i] = static_cast<std::uint8_t>((first_ifd >> (8 * i)) & 0xFF);
        return bytes;
    }

private:
    void align()
    {
        if (bytes_.size() % 2 != 0)
            bytes_.push_back(0);
    }

    std::vector<std::uint8_t> bytes_;
};

inline IfdEntry short_entry(unsigned tag, unsigned value)
{
    return {tag, tiff_short, 1, value};
}

inline IfdEntry long_entry(unsigned tag, std::uint32_t value)
{
    return {tag, tiff_long, 1, value};
}

// Balises de l'image.
inline constexpr unsigned tag_new_subfile_type = 0x00FE;
inline constexpr unsigned tag_image_width = 0x0100;
inline constexpr unsigned tag_image_length = 0x0101;
inline constexpr unsigned tag_compression = 0x0103;
inline constexpr unsigned tag_make = 0x010F;
inline constexpr unsigned tag_strip_offsets = 0x0111;
inline constexpr unsigned tag_orientation = 0x0112;
inline constexpr unsigned tag_strip_byte_counts = 0x0117;
inline constexpr unsigned tag_sub_ifds = 0x014A;
inline constexpr unsigned tag_jpeg_offset = 0x0201;
inline constexpr unsigned tag_jpeg_length = 0x0202;
inline constexpr unsigned tag_dng_version = 0xC612;

// Un DNG à la manière d'Adobe : l'IFD0 est la vignette, en RGB non
// compressé ; le premier sous-IFD est la photo brute, le second l'aperçu
// JPEG par bandes (compression 7).
inline std::vector<std::uint8_t> dng_with_preview(const std::vector<std::uint8_t>& preview, unsigned width,
                                                  unsigned height, unsigned orientation = 1)
{
    TiffBuilder tiff;
    const std::vector<std::uint8_t> rgb(2 * 2 * 3, 0x80);
    const std::vector<std::uint8_t> sensor(16, 0x10);
    const auto rgb_at = tiff.block(rgb);
    const auto sensor_at = tiff.block(sensor);
    const auto preview_at = tiff.block(preview);
    const auto raw_ifd = tiff.ifd({long_entry(tag_new_subfile_type, 0), long_entry(tag_image_width, 4),
                                   long_entry(tag_image_length, 4), short_entry(tag_compression, 1),
                                   long_entry(tag_strip_offsets, sensor_at),
                                   long_entry(tag_strip_byte_counts, static_cast<std::uint32_t>(sensor.size()))});
    const auto preview_ifd =
        tiff.ifd({long_entry(tag_new_subfile_type, 1), long_entry(tag_image_width, width),
                  long_entry(tag_image_length, height), short_entry(tag_compression, 7),
                  long_entry(tag_strip_offsets, preview_at),
                  long_entry(tag_strip_byte_counts, static_cast<std::uint32_t>(preview.size()))});
    const std::vector<std::uint8_t> sub_ifds_bytes = [&] {
        std::vector<std::uint8_t> out;
        put32le(out, raw_ifd);
        put32le(out, preview_ifd);
        return out;
    }();
    const auto sub_ifds_at = tiff.block(sub_ifds_bytes);
    const std::vector<std::uint8_t> version{1, 4, 0, 0};
    const auto ifd0 = tiff.ifd({long_entry(tag_new_subfile_type, 1), long_entry(tag_image_width, 2),
                                long_entry(tag_image_length, 2), short_entry(tag_compression, 1),
                                long_entry(tag_strip_offsets, rgb_at), short_entry(tag_orientation, orientation),
                                long_entry(tag_strip_byte_counts, static_cast<std::uint32_t>(rgb.size())),
                                {tag_sub_ifds, tiff_long, 2, sub_ifds_at},
                                {tag_dng_version, 1, 4, 0x00000401}});
    return tiff.finish(ifd0);
}

// Un CR2 : « CR » après l'en-tête, l'IFD0 porte le grand aperçu JPEG par
// bande, l'IFD1 la vignette.
inline std::vector<std::uint8_t> cr2_with_previews(const std::vector<std::uint8_t>& large, unsigned width,
                                                   unsigned height, const std::vector<std::uint8_t>& small,
                                                   unsigned orientation = 1)
{
    TiffBuilder tiff(0x2A, {'C', 'R', 2, 0, 0, 0, 0, 0});
    const auto large_at = tiff.block(large);
    const auto small_at = tiff.block(small);
    const auto ifd1 = tiff.ifd({short_entry(tag_compression, 6), long_entry(tag_jpeg_offset, small_at),
                                long_entry(tag_jpeg_length, static_cast<std::uint32_t>(small.size()))});
    const auto ifd0 = tiff.ifd({long_entry(tag_image_width, width), long_entry(tag_image_length, height),
                                short_entry(tag_compression, 6), long_entry(tag_strip_offsets, large_at),
                                short_entry(tag_orientation, orientation),
                                long_entry(tag_strip_byte_counts, static_cast<std::uint32_t>(large.size()))},
                               ifd1);
    return tiff.finish(ifd0);
}

// Un NEF, un ARW : un TIFF dont l'IFD0 porte la vignette, et un sous-IFD le
// grand aperçu, en JPEG désigné par JPEGInterchangeFormat.
inline std::vector<std::uint8_t> tiff_raw_with_previews(const std::vector<std::uint8_t>& large,
                                                        const std::vector<std::uint8_t>& small,
                                                        unsigned orientation = 1)
{
    TiffBuilder tiff;
    const auto large_at = tiff.block(large);
    const auto small_at = tiff.block(small);
    const auto sub_ifd = tiff.ifd({long_entry(tag_new_subfile_type, 1), short_entry(tag_compression, 6),
                                   long_entry(tag_jpeg_offset, large_at),
                                   long_entry(tag_jpeg_length, static_cast<std::uint32_t>(large.size()))});
    const auto ifd0 = tiff.ifd({long_entry(tag_new_subfile_type, 1), short_entry(tag_compression, 6),
                                short_entry(tag_orientation, orientation), long_entry(tag_sub_ifds, sub_ifd),
                                long_entry(tag_jpeg_offset, small_at),
                                long_entry(tag_jpeg_length, static_cast<std::uint32_t>(small.size()))});
    return tiff.finish(ifd0);
}

// Un RW2 : mot magique 0x55, l'aperçu dans la balise PreviewImage (0x2E) de
// l'IFD0, un JPEG complet qui porte lui-même l'EXIF de la photo.
inline std::vector<std::uint8_t> rw2_with_preview(const std::vector<std::uint8_t>& preview)
{
    TiffBuilder tiff(0x55, {});
    const auto preview_at = tiff.block(preview);
    const auto ifd0 = tiff.ifd({{0x002E, tiff_undefined, static_cast<std::uint32_t>(preview.size()), preview_at}});
    return tiff.finish(ifd0);
}

// Un RAF : l'en-tête FUJIFILM, le décalage et la taille du JPEG embarqué
// (gros-boutistes) à l'octet 84, ceux du TIFF à l'octet 100 (ici, rien qui
// soit un TIFF), puis le JPEG, qui porte l'EXIF de la photo.
inline std::vector<std::uint8_t> raf_with_preview(const std::vector<std::uint8_t>& jpeg)
{
    const std::string magic = "FUJIFILMCCD-RAW 0201FF383501";
    std::vector<std::uint8_t> raf(magic.begin(), magic.end());
    raf.resize(84, 0);
    put32be(raf, 108);
    put32be(raf, static_cast<std::uint32_t>(jpeg.size()));
    raf.resize(100, 0);
    put32be(raf, 0);
    put32be(raf, 4);
    raf.insert(raf.end(), jpeg.begin(), jpeg.end());
    return raf;
}

// Une boîte ISO de taille et de type donnés.
inline std::vector<std::uint8_t> iso_box(const char (&type)[5], std::span<const std::uint8_t> payload)
{
    std::vector<std::uint8_t> box;
    put32be(box, static_cast<std::uint32_t>(8 + payload.size()));
    box.insert(box.end(), type, type + 4);
    box.insert(box.end(), payload.begin(), payload.end());
    return box;
}

inline void put16be(std::vector<std::uint8_t>& out, unsigned value)
{
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

// Un CR3 : ftyp « crx », moov portant la boîte Canon (CMT1, l'IFD0 de la
// photo, et THMB, la vignette), puis la boîte de l'aperçu (PRVW), selon
// https://github.com/lclevy/canon_cr3 comme Exiv2 la lit.
inline std::vector<std::uint8_t> cr3_with_previews(const std::vector<std::uint8_t>& large, unsigned width,
                                                   unsigned height, const std::vector<std::uint8_t>& small,
                                                   unsigned small_width, unsigned small_height,
                                                   unsigned orientation = 1)
{
    static constexpr std::uint8_t canon_uuid[16] = {0x85, 0xC0, 0xB6, 0x87, 0x82, 0x0F, 0x11, 0xE0,
                                                    0x81, 0x11, 0xF4, 0xCE, 0x46, 0x2B, 0x6A, 0x48};
    static constexpr std::uint8_t preview_uuid[16] = {0xEA, 0xF4, 0x2B, 0x5E, 0x1C, 0x98, 0x4B, 0x88,
                                                      0xB9, 0xFB, 0xB7, 0xDC, 0x40, 0x6E, 0x4D, 0x16};

    const std::vector<std::uint8_t> ftyp_payload{'c', 'r', 'x', ' ', 0, 0, 0, 1, 'c', 'r', 'x', ' ', 'i', 's', 'o', 'm'};
    auto file = iso_box("ftyp", ftyp_payload);

    TiffBuilder ifd0_tiff;
    const auto cmt1 = ifd0_tiff.finish(ifd0_tiff.ifd({short_entry(tag_orientation, orientation)}));

    // THMB, version 0 : largeur, hauteur, taille du JPEG, quatre octets, le JPEG.
    std::vector<std::uint8_t> thmb{0, 0, 0, 0};
    put16be(thmb, small_width);
    put16be(thmb, small_height);
    put32be(thmb, static_cast<std::uint32_t>(small.size()));
    put32be(thmb, 0);
    thmb.insert(thmb.end(), small.begin(), small.end());

    std::vector<std::uint8_t> canon(std::begin(canon_uuid), std::end(canon_uuid));
    const auto cmt1_box = iso_box("CMT1", cmt1);
    const auto thmb_box = iso_box("THMB", thmb);
    canon.insert(canon.end(), cmt1_box.begin(), cmt1_box.end());
    canon.insert(canon.end(), thmb_box.begin(), thmb_box.end());
    const auto moov = iso_box("moov", iso_box("uuid", canon));
    file.insert(file.end(), moov.begin(), moov.end());

    // PRVW, version 0 : deux octets, largeur, hauteur, deux octets, taille, le JPEG.
    std::vector<std::uint8_t> prvw{0, 0, 0, 0, 0, 0};
    put16be(prvw, width);
    put16be(prvw, height);
    put16be(prvw, 0);
    put32be(prvw, static_cast<std::uint32_t>(large.size()));
    prvw.insert(prvw.end(), large.begin(), large.end());

    std::vector<std::uint8_t> preview(std::begin(preview_uuid), std::end(preview_uuid));
    preview.insert(preview.end(), 8, 0);
    const auto prvw_box = iso_box("PRVW", prvw);
    preview.insert(preview.end(), prvw_box.begin(), prvw_box.end());
    const auto uuid = iso_box("uuid", preview);
    file.insert(file.end(), uuid.begin(), uuid.end());
    return file;
}

} // namespace test_support
