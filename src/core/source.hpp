#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace transfertphoto {

// Un fichier tel que le voit une source. Le chemin est relatif à la racine de
// la source, en UTF-8, avec des « / » : une source n'est pas forcément un
// système de fichiers (un téléphone en MTP n'en est pas un), donc je ne promets
// pas un std::filesystem::path.
struct SourceEntry {
    std::string relative_path;
    std::uint64_t size = 0;
    std::chrono::system_clock::time_point modified;
    // Attribut « caché » du système, porté par le fichier ou par l'un de ses
    // dossiers sous la racine. Les noms qui commencent par un point ne sont pas
    // traités ici : c'est l'inventaire qui en décide.
    bool hidden = false;
};

// Ce qui n'a pas pu être lu pendant un parcours, qui continue malgré tout.
struct SourceError {
    std::string relative_path; // vide pour la racine
    std::error_code error;
};

enum class ScanOutcome {
    completed,
    interrupted,        // arrêt demandé par le std::stop_token
    source_unavailable, // source absente au départ, ou disparue en cours de route
};

struct ScanResult {
    ScanOutcome outcome = ScanOutcome::completed;
    std::vector<SourceError> errors;
};

// Un fichier d'une source, tenu ouvert d'une lecture à l'autre. Sur un appareil,
// ouvrir coûte cher : par gphoto2, GVFS télécharge alors le fichier entier.
//
// La source doit lui survivre. Un seul fil à la fois.
class SourceFile {
public:
    SourceFile() = default;
    SourceFile(const SourceFile&) = delete;
    SourceFile& operator=(const SourceFile&) = delete;
    virtual ~SourceFile() = default;

    // Mêmes promesses que Source::read_range().
    virtual std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) = 0;
};

// Ce que l'inventaire et le transfert attendent d'une source : un dossier, une
// carte, plus tard un téléphone ou un appareil photo.
class Source {
public:
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    virtual ~Source() = default;

    // Nom à montrer dans la fenêtre et dans le journal.
    [[nodiscard]] virtual std::string display_name() const = 0;

    // Faux pour une source absente : téléphone débranché, carte retirée. Elle
    // peut revenir ; PatientSource (patient_source.hpp) attend son retour.
    [[nodiscard]] virtual bool is_available() const = 0;

    // Parcourt toute la source et appelle on_entry pour chaque fichier, dans un
    // ordre quelconque. Un élément illisible est noté dans le résultat sans
    // arrêter le parcours ; une source qui disparaît l'arrête.
    virtual ScanResult scan(const std::function<void(const SourceEntry&)>& on_entry,
                            std::stop_token stop) = 0;

    // Lit dans buffer les octets d'un fichier à partir de offset, et rend le
    // nombre d'octets lus : moins que la taille du tampon quand la fin du
    // fichier arrive avant, zéro à partir de la fin, sans que ce soit une
    // erreur. La signature ne lit que la tête ; les métadonnées vont chercher
    // ce dont elles ont besoin n'importe où dans le fichier.
    virtual std::size_t read_range(std::string_view relative_path,
                                   std::uint64_t offset,
                                   std::span<std::byte> buffer,
                                   std::error_code& error) = 0;

    // Le même fichier pour plusieurs lectures. Jamais nul : le fichier ne
    // s'ouvre qu'à la première, qui rend l'erreur s'il manque. Par défaut,
    // chaque lecture passe par read_range().
    [[nodiscard]] virtual std::unique_ptr<SourceFile> open_file(std::string_view relative_path);

    // Vrai pour un téléphone ou un appareil photo : chaque ouverture et chaque
    // octet lu s'y paient, et rien n'en reste dans le cache du système.
    [[nodiscard]] virtual bool is_device() const { return false; }

    std::size_t read_head(std::string_view relative_path,
                          std::span<std::byte> buffer,
                          std::error_code& error)
    {
        return read_range(relative_path, 0, buffer, error);
    }

    // Le chemin du fichier sur le système de fichiers de cette machine, quand
    // la source en est un. Un téléphone n'en a pas. Sert à projeter un fichier
    // en mémoire sans le lire en entier.
    [[nodiscard]] virtual std::optional<std::filesystem::path>
    local_path(std::string_view /*relative_path*/) const
    {
        return std::nullopt;
    }

    // Vrai si un fichier supprimé ici va à la corbeille du système ; faux si
    // la suppression est définitive, et demande donc la double confirmation.
    // Un téléphone ou un appareil photo n'a pas de corbeille.
    [[nodiscard]] virtual bool has_trash() const { return false; }

    // Supprime un fichier pour de bon, sans corbeille. Une source qui ne le
    // permet pas rend std::errc::operation_not_supported et ne touche à rien.
    // Ne pas l'appeler directement : delete_from_source() (deleter.hpp) passe
    // par la corbeille quand il y en a une et vérifie la confirmation.
    [[nodiscard]] virtual std::error_code remove_permanently(std::string_view /*relative_path*/)
    {
        return std::make_error_code(std::errc::operation_not_supported);
    }

    // Vrai tant que l'appareil est là mais dresse encore la liste de ses
    // photos : is_available() est faux, et il n'y a qu'à patienter. Ne demande
    // rien à l'appareil.
    [[nodiscard]] virtual bool is_preparing() const { return false; }

    // Vrai pour un iPhone ou un iPad qui peut fabriquer une copie JPEG de ses
    // photos HEIC et la donner à leur place, selon un de ses réglages. Rien ne
    // distingue une telle copie d'un JPEG pris tel quel : ni les doublons ni la
    // relecture ne la voient, il n'y a qu'à prévenir.
    [[nodiscard]] virtual bool may_convert_photos() const { return false; }

    // Combien de fois la source est partie puis revenue, pour celle dont on
    // attend le retour (patient_source.hpp). Quand ce nombre change, un fichier
    // lu pour partie avant et pour partie après n'est peut-être plus le même.
    [[nodiscard]] virtual std::uint64_t return_count() const { return 0; }
};

} // namespace transfertphoto
