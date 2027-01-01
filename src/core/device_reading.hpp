#pragma once

#include "core/source.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace transfertphoto {

// De quoi lire un téléphone ou un appareil photo sans lui redemander ce qu'il
// a déjà donné. Sur un dossier local, ces enveloppes ne font que passer la
// main : le système garde déjà en mémoire ce qui vient d'être lu.

// L'unité de ce qu'on garde ; c'est aussi celle des lectures d'Exiv2, de
// FFmpeg, et du début comparé à la recherche des doublons.
inline constexpr std::size_t device_block_size = 64 * 1024;

// Une source qui passe tout à une autre. Celle-ci doit lui survivre.
class ForwardingSource : public Source {
public:
    explicit ForwardingSource(Source& source) : source_(source) {}

    [[nodiscard]] std::string display_name() const override { return source_.display_name(); }
    [[nodiscard]] bool is_available() const override { return source_.is_available(); }
    ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop) override
    {
        return source_.scan(on_entry, stop);
    }
    // Par open_file(), que chaque enveloppe définit : une seule façon de lire.
    std::size_t read_range(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        return open_file(relative_path)->read(offset, buffer, error);
    }
    [[nodiscard]] std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override
    {
        return source_.open_file(relative_path);
    }
    [[nodiscard]] bool is_device() const override { return source_.is_device(); }
    [[nodiscard]] std::optional<std::filesystem::path> local_path(std::string_view relative_path) const override
    {
        return source_.local_path(relative_path);
    }
    [[nodiscard]] bool has_trash() const override { return source_.has_trash(); }
    [[nodiscard]] std::error_code remove_permanently(std::string_view relative_path) override
    {
        return source_.remove_permanently(relative_path);
    }
    [[nodiscard]] bool may_convert_photos() const override { return source_.may_convert_photos(); }
    [[nodiscard]] std::uint64_t return_count() const override { return source_.return_count(); }

protected:
    Source& source_;
};

// Un fichier dont plusieurs lecteurs se servent à la suite : l'aperçu, puis la
// photo entière. Il n'est ouvert qu'une fois, et sur un appareil les petites
// lectures se font par blocs, les derniers restant en mémoire. Les autres
// fichiers de la source se lisent au travers, sans rien garder.
//
// Le temps d'un travail, dans un seul fil.
class KeptFileSource final : public ForwardingSource {
public:
    KeptFileSource(Source& source, std::string relative_path);

    [[nodiscard]] std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override;

    // Lit tout le fichier d'un coup et le garde, pour un format qui se décode
    // en entier : ses métadonnées n'auront pas été lues à part. Sans effet hors
    // d'un appareil. Une erreur se retrouvera à la lecture suivante.
    void keep_whole(std::uint64_t size);

private:
    class View;
    struct Block {
        std::uint64_t index = 0;
        std::uint64_t used = 0; // rang de sa dernière lecture
        std::vector<std::byte> bytes;
    };

    std::size_t read_kept(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error);
    // Nul en cas d'erreur. Valable jusqu'à l'appel suivant.
    const Block* block_at(std::uint64_t index, std::error_code& error);
    void forget_if_returned();

    std::string path_;
    std::unique_ptr<SourceFile> file_;
    std::vector<Block> blocks_;
    std::uint64_t uses_ = 0;
    std::optional<std::vector<std::byte>> whole_;
    std::uint64_t returns_ = 0;
};

// Le début de chaque fichier d'un appareil, gardé le temps d'une analyse : la
// signature, la date de la plupart des JPEG et le début comparé à la recherche
// des doublons s'y lisent tous les trois, et l'appareil n'ouvre le fichier
// qu'une fois.
//
// Dans un seul fil. Hors d'un appareil, ne garde rien.
class HeadCacheSource final : public ForwardingSource {
public:
    // Au-delà de ce volume, les débuts suivants ne sont plus gardés : quelque
    // quatre mille fichiers, à relire au lieu d'occuper la mémoire.
    static constexpr std::size_t default_budget = std::size_t{256} * 1024 * 1024;

    explicit HeadCacheSource(Source& source, std::size_t budget = default_budget);

    [[nodiscard]] std::unique_ptr<SourceFile> open_file(std::string_view relative_path) override;

private:
    class HeadFile;

    void forget_if_returned();

    std::unordered_map<std::string, std::vector<std::byte>> heads_;
    std::size_t budget_;
    std::size_t kept_ = 0;
    std::uint64_t returns_ = 0;
};

} // namespace transfertphoto
