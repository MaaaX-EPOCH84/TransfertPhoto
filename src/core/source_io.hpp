#pragma once

#include "core/source.hpp"

#include <exiv2/basicio.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace transfertphoto {

// Ce par quoi Exiv2 lit un fichier d'une source, quelle qu'elle soit.
//
// Je ne lui donne jamais le chemin du fichier, même pour un dossier local : il
// l'ouvre avec std::fopen, qui sous Windows ne comprend pas un chemin UTF-8
// accentué. Tout passe donc par Source::read_range, en blocs gardés en mémoire,
// Exiv2 lisant souvent octet par octet.
//
// Exiv2 demande le fichier entier (mmap) pour les formats bâtis sur TIFF, et
// pour les aperçus de tous les RAW. Un fichier local est alors projeté en
// mémoire par le système, qui ne lit que les pages touchées. Celui d'un
// téléphone ne se projette pas, et le lire en entier coûterait vingt ou trente
// mégaoctets par photo : je rends une image du fichier où ne sont lus que les
// répertoires et leurs valeurs, le reste à zéro. À qui cherche un aperçu de
// demander ensuite ce qui lui manque, par load().
//
// Lecture seule : toute écriture échoue.
class SourceIo final : public Exiv2::BasicIo {
public:
    // size : la taille annoncée par le parcours de la source.
    SourceIo(Source& source, std::string relative_path, std::uint64_t size);

    // Une partie du fichier seulement, vue comme un fichier : le JPEG que porte
    // un RAF. La plage doit être dans le fichier.
    SourceIo(Source& source, std::string relative_path, std::uint64_t start, std::uint64_t size);
    ~SourceIo() override;

    SourceIo(const SourceIo&) = delete;
    SourceIo& operator=(const SourceIo&) = delete;

    int open() override;
    int close() override;

    size_t write(const Exiv2::byte* data, size_t count) override;
    size_t write(Exiv2::BasicIo& source) override;
    int putb(Exiv2::byte data) override;
    void transfer(Exiv2::BasicIo& source) override;

    Exiv2::DataBuf read(size_t count) override;
    size_t read(Exiv2::byte* buffer, size_t count) override;
    int getb() override;
    int seek(int64_t offset, Position from) override;

    Exiv2::byte* mmap(bool writeable = false) override;
    int munmap() override;

    [[nodiscard]] size_t tell() const override;
    [[nodiscard]] size_t size() const override;
    [[nodiscard]] bool isopen() const override;
    [[nodiscard]] int error() const override;
    [[nodiscard]] bool eof() const override;
    [[nodiscard]] const std::string& path() const noexcept override;
    void populateFakeData() override;

    // La dernière erreur rendue par la source, pour dire pourquoi Exiv2 a
    // échoué : fichier disparu, téléphone débranché...
    [[nodiscard]] const std::error_code& source_error() const { return source_error_; }

    static constexpr std::size_t block_size = 64 * 1024;

    // Vrai si mmap() a rendu une image du fichier où il manque des octets.
    [[nodiscard]] bool is_partial() const { return image_ && !image_whole_; }

    // Lit ce qui manque de cette plage dans l'image rendue par mmap(), qui ne
    // change pas d'adresse. Faux si la plage sort du fichier ou ne se lit pas.
    bool load(std::uint64_t offset, std::uint64_t count);

    // Lit tout le fichier : mmap() rendra désormais l'image entière.
    bool load_all();

    // Un RAF porte le JPEG de l'appareil, et l'EXIF de la photo avec lui : sa
    // place dans le fichier, ou rien si ce n'est pas un RAF.
    struct Range {
        std::uint64_t start = 0;
        std::uint64_t size = 0;
    };
    [[nodiscard]] static std::optional<Range> jpeg_inside_raf(Source& source, std::string_view relative_path,
                                                              std::uint64_t size);

    // L'endroit de l'image d'où viennent ces octets, qu'Exiv2 en a copiés, ou
    // rien s'ils n'en viennent pas. Le début de la plage doit être lu.
    [[nodiscard]] std::optional<std::uint64_t> find(std::span<const Exiv2::byte> copied) const;

    // Les octets d'une plage de l'image.
    [[nodiscard]] std::span<const Exiv2::byte> bytes(std::uint64_t offset, std::uint64_t count) const;

private:
    class MappedFile;
    struct FreeImage {
        void operator()(Exiv2::byte* image) const noexcept { std::free(image); }
    };

    bool load_block(std::uint64_t index);
    [[nodiscard]] bool has_image_block(std::uint64_t index) const;
    void make_image();

    Source& source_;
    std::string relative_path_;
    std::uint64_t start_ = 0;
    std::uint64_t size_;
    std::unique_ptr<SourceFile> file_;

    std::uint64_t position_ = 0;
    bool open_ = false;
    bool eof_ = false;
    bool failed_ = false;
    std::error_code source_error_;

    std::vector<Exiv2::byte> block_;
    std::uint64_t block_index_ = 0;
    bool block_loaded_ = false;

    // Ce que mmap() a rendu : une projection du fichier local, ou son image,
    // lue par blocs et gardée jusqu'au bout, Exiv2 la redemandant sans cesse.
    std::unique_ptr<MappedFile> mapped_;
    std::unique_ptr<Exiv2::byte[], FreeImage> image_;
    std::vector<bool> image_blocks_;
    bool image_whole_ = false;
};

} // namespace transfertphoto
