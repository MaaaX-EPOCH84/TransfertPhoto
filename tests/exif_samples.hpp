#pragma once

// Fichiers à métadonnées EXIF fabriqués octet par octet, sans image : Exiv2
// n'en a pas besoin pour lire les métadonnées.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace test_support {

inline void put16le(std::vector<std::uint8_t>& out, unsigned value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

inline void put32le(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    put16le(out, value & 0xFFFF);
    put16le(out, value >> 16);
}

inline void put32be(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
}

// Une balise de type ASCII, le zéro final ajouté.
struct AsciiTag {
    unsigned tag;
    std::string value;
};

// Balises courantes.
inline constexpr unsigned tag_date_time = 0x0132;           // IFD0, date de retouche
inline constexpr unsigned tag_date_time_original = 0x9003;  // EXIF
inline constexpr unsigned tag_date_time_digitized = 0x9004; // EXIF
inline constexpr unsigned tag_subsec_original = 0x9291;     // EXIF
inline constexpr unsigned tag_subsec_digitized = 0x9292;    // EXIF

// Un TIFF petit-boutiste : l'IFD0 porte ses balises et le pointeur vers
// l'IFD EXIF, qui porte les siennes. Balises à donner dans l'ordre croissant.
inline std::vector<std::uint8_t> tiff_with_tags(const std::vector<AsciiTag>& ifd0,
                                                const std::vector<AsciiTag>& exif)
{
    constexpr std::uint32_t ifd0_offset = 8;
    const auto ifd_size = [](std::size_t count) { return static_cast<std::uint32_t>(2 + 12 * count + 4); };
    const std::uint32_t exif_offset = ifd0_offset + ifd_size(ifd0.size() + 1);
    std::uint32_t data_offset = exif_offset + ifd_size(exif.size());

    std::vector<std::uint8_t> tiff{'I', 'I', 0x2A, 0x00};
    put32le(tiff, ifd0_offset);
    std::vector<std::uint8_t> data;

    // Une valeur de quatre octets au plus tient dans l'entrée elle-même.
    const auto put_entry = [&](const AsciiTag& entry) {
        std::vector<std::uint8_t> value(entry.value.begin(), entry.value.end());
        value.push_back(0);
        put16le(tiff, entry.tag);
        put16le(tiff, 2); // ASCII
        put32le(tiff, static_cast<std::uint32_t>(value.size()));
        if (value.size() <= 4) {
            value.resize(4, 0);
            tiff.insert(tiff.end(), value.begin(), value.end());
        } else {
            put32le(tiff, data_offset + static_cast<std::uint32_t>(data.size()));
            data.insert(data.end(), value.begin(), value.end());
            if (data.size() % 2 != 0)
                data.push_back(0);
        }
    };

    put16le(tiff, static_cast<unsigned>(ifd0.size() + 1));
    bool pointer_written = false;
    const auto put_pointer = [&] {
        put16le(tiff, 0x8769); // ExifIFDPointer
        put16le(tiff, 4);      // LONG
        put32le(tiff, 1);
        put32le(tiff, exif_offset);
        pointer_written = true;
    };
    for (const auto& entry : ifd0) {
        if (!pointer_written && entry.tag > 0x8769)
            put_pointer();
        put_entry(entry);
    }
    if (!pointer_written)
        put_pointer();
    put32le(tiff, 0);

    put16le(tiff, static_cast<unsigned>(exif.size()));
    for (const auto& entry : exif)
        put_entry(entry);
    put32le(tiff, 0);

    tiff.insert(tiff.end(), data.begin(), data.end());
    return tiff;
}

inline std::vector<std::uint8_t> tiff_with_capture_date(const std::string& date)
{
    return tiff_with_tags({}, {{tag_date_time_original, date}});
}

// Un JPEG réduit à son bloc APP1, qui porte le TIFF.
inline std::vector<std::uint8_t> jpeg_with_tiff(const std::vector<std::uint8_t>& tiff)
{
    std::vector<std::uint8_t> jpeg{0xFF, 0xD8, 0xFF, 0xE1};
    const auto length = static_cast<unsigned>(2 + 6 + tiff.size());
    jpeg.push_back(static_cast<std::uint8_t>(length >> 8));
    jpeg.push_back(static_cast<std::uint8_t>(length & 0xFF));
    jpeg.insert(jpeg.end(), {'E', 'x', 'i', 'f', 0, 0});
    jpeg.insert(jpeg.end(), tiff.begin(), tiff.end());
    jpeg.insert(jpeg.end(), {0xFF, 0xD9});
    return jpeg;
}

inline std::vector<std::uint8_t> jpeg_with_capture_date(const std::string& date)
{
    return jpeg_with_tiff(tiff_with_capture_date(date));
}

// Un JPEG sans aucune métadonnée.
inline std::vector<std::uint8_t> bare_jpeg()
{
    return {0xFF, 0xD8, 0xFF, 0xD9};
}

inline std::uint32_t crc32(const std::uint8_t* data, std::size_t size)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

inline void put_png_chunk(std::vector<std::uint8_t>& png, const char (&type)[5],
                          const std::vector<std::uint8_t>& data)
{
    put32be(png, static_cast<std::uint32_t>(data.size()));
    std::vector<std::uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    put32be(png, crc32(body.data(), body.size()));
}

// Un PNG d'un pixel gris, dont le bloc eXIf porte le TIFF.
inline std::vector<std::uint8_t> png_with_tiff(const std::vector<std::uint8_t>& tiff)
{
    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> header;
    put32be(header, 1);                 // largeur
    put32be(header, 1);                 // hauteur
    header.insert(header.end(), {8, 0, 0, 0, 0}); // 8 bits, gris, sans entrelacement
    put_png_chunk(png, "IHDR", header);
    put_png_chunk(png, "eXIf", tiff);
    put_png_chunk(png, "IEND", {});
    return png;
}

// Un WebP sans image : un bloc VP8X qui annonce l'EXIF, puis le bloc EXIF.
inline std::vector<std::uint8_t> webp_with_tiff(const std::vector<std::uint8_t>& tiff)
{
    std::vector<std::uint8_t> chunks{'W', 'E', 'B', 'P', 'V', 'P', '8', 'X'};
    put32le(chunks, 10);
    chunks.insert(chunks.end(), {0x08, 0, 0, 0, 0, 0, 0, 0, 0, 0}); // drapeau EXIF, 1 × 1
    chunks.insert(chunks.end(), {'E', 'X', 'I', 'F'});
    put32le(chunks, static_cast<std::uint32_t>(tiff.size()));
    chunks.insert(chunks.end(), tiff.begin(), tiff.end());
    if (tiff.size() % 2 != 0)
        chunks.push_back(0);

    std::vector<std::uint8_t> webp{'R', 'I', 'F', 'F'};
    put32le(webp, static_cast<std::uint32_t>(chunks.size()));
    webp.insert(webp.end(), chunks.begin(), chunks.end());
    return webp;
}

// Une vraie petite vignette JPEG de 160 × 120 (un dégradé), faite par
// ImageMagick : convert -size 160x120 gradient:'#d04020-#2040d0' -strip
// -quality 40.
inline const std::vector<std::uint8_t>& sample_thumbnail()
{
    static const std::vector<std::uint8_t> bytes{
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x14, 0x0E, 0x0F, 0x12, 0x0F, 0x0D, 0x14,
    0x12, 0x10, 0x12, 0x17, 0x15, 0x14, 0x18, 0x1E, 0x32, 0x21, 0x1E, 0x1C, 0x1C, 0x1E, 0x3D, 0x2C,
    0x2E, 0x24, 0x32, 0x49, 0x40, 0x4C, 0x4B, 0x47, 0x40, 0x46, 0x45, 0x50, 0x5A, 0x73, 0x62, 0x50,
    0x55, 0x6D, 0x56, 0x45, 0x46, 0x64, 0x88, 0x65, 0x6D, 0x77, 0x7B, 0x81, 0x82, 0x81, 0x4E, 0x60,
    0x8D, 0x97, 0x8C, 0x7D, 0x96, 0x73, 0x7E, 0x81, 0x7C, 0xFF, 0xDB, 0x00, 0x43, 0x01, 0x15, 0x17,
    0x17, 0x1E, 0x1A, 0x1E, 0x3B, 0x21, 0x21, 0x3B, 0x7C, 0x53, 0x46, 0x53, 0x7C, 0x7C, 0x7C, 0x7C,
    0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C,
    0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C,
    0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0xFF, 0xC0,
    0x00, 0x11, 0x08, 0x00, 0x78, 0x00, 0xA0, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
    0x01, 0xFF, 0xC4, 0x00, 0x16, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x04, 0xFF, 0xC4, 0x00, 0x14, 0x10, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xC4, 0x00, 0x17, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x04, 0x05, 0xFF, 0xC4, 0x00, 0x16, 0x11, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x12,
    0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00, 0xCA, 0x20,
    0xC5, 0x97, 0x6A, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8,
    0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA0, 0x82,
    0xD9, 0x4A, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81,
    0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA0, 0x82, 0xD9,
    0x46, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92,
    0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0xA8, 0x81, 0x92, 0x82, 0x0B, 0xE5, 0x2A,
    0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2,
    0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0x82, 0x0B, 0x65, 0x2A, 0xA2,
    0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06,
    0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0x82, 0x0B, 0x65, 0x2A, 0xA2, 0x06,
    0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A,
    0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0x82, 0x0B, 0x65, 0x2A, 0xA2, 0x06, 0x4A,
    0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2,
    0x06, 0x4A, 0xA2, 0x06, 0x4A, 0xA2, 0x06, 0x4A, 0x00, 0xAC, 0x4A, 0x80, 0x10, 0xA0, 0x04, 0x28,
    0x01, 0x0A, 0x00, 0x42, 0x80, 0x10, 0xA0, 0x04, 0x28, 0x01, 0x0A, 0x00, 0x42, 0x80, 0x10, 0xAF,
    0xFF, 0xD9,
    };
    return bytes;
}

// Un TIFF dont l'IFD0 porte l'orientation et le pointeur EXIF, l'IFD EXIF la
// date, et l'IFD1 la vignette JPEG : la forme d'un APP1 d'appareil photo.
inline std::vector<std::uint8_t> tiff_with_thumbnail(const std::string& date, const std::vector<std::uint8_t>& thumbnail,
                                                     unsigned orientation = 1)
{
    constexpr std::uint32_t ifd0 = 8;
    constexpr std::uint32_t ifd0_size = 2 + 12 * 2 + 4;
    constexpr std::uint32_t exif_ifd = ifd0 + ifd0_size;
    constexpr std::uint32_t exif_size = 2 + 12 + 4;
    constexpr std::uint32_t ifd1 = exif_ifd + exif_size;
    constexpr std::uint32_t ifd1_size = 2 + 12 * 3 + 4;
    const std::uint32_t date_offset = ifd1 + ifd1_size;
    const std::uint32_t thumbnail_offset = date_offset + static_cast<std::uint32_t>(date.size() + 1);

    std::vector<std::uint8_t> tiff{'I', 'I', 0x2A, 0x00};
    put32le(tiff, ifd0);

    put16le(tiff, 2);
    put16le(tiff, 0x0112); // Orientation, SHORT
    put16le(tiff, 3);
    put32le(tiff, 1);
    put16le(tiff, orientation);
    put16le(tiff, 0);
    put16le(tiff, 0x8769); // ExifIFDPointer
    put16le(tiff, 4);
    put32le(tiff, 1);
    put32le(tiff, exif_ifd);
    put32le(tiff, ifd1);   // IFD suivant : la vignette

    put16le(tiff, 1);
    put16le(tiff, tag_date_time_original);
    put16le(tiff, 2);
    put32le(tiff, static_cast<std::uint32_t>(date.size() + 1));
    put32le(tiff, date_offset);
    put32le(tiff, 0);

    put16le(tiff, 3);
    put16le(tiff, 0x0103); // Compression : JPEG
    put16le(tiff, 3);
    put32le(tiff, 1);
    put16le(tiff, 6);
    put16le(tiff, 0);
    put16le(tiff, 0x0201); // JPEGInterchangeFormat
    put16le(tiff, 4);
    put32le(tiff, 1);
    put32le(tiff, thumbnail_offset);
    put16le(tiff, 0x0202); // JPEGInterchangeFormatLength
    put16le(tiff, 4);
    put32le(tiff, 1);
    put32le(tiff, static_cast<std::uint32_t>(thumbnail.size()));
    put32le(tiff, 0);

    tiff.insert(tiff.end(), date.begin(), date.end());
    tiff.push_back(0);
    tiff.insert(tiff.end(), thumbnail.begin(), thumbnail.end());
    return tiff;
}

} // namespace test_support
