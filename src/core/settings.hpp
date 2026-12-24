#pragma once

#include "core/device.hpp"
#include "core/duplicate_decisions.hpp"
#include "core/series.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace transfertphoto {

// Ce qui se reprend d'une fois sur l'autre. « Appliquer à tous » n'en est
// pas : il ne vaut que pour le transfert en cours.
struct Settings {
    std::string source;      // UTF-8 ; vide si rien n'a encore été choisi
    // L'appareil choisi comme source, à la place du dossier. Le dossier reste
    // gardé à côté.
    std::optional<DeviceInfo> source_device;
    std::string destination; // UTF-8
    TransferMode mode = TransferMode::copy;
    bool sort_by_date = true;
    bool verify_copies = false;
    SeriesStrictness series = SeriesStrictness::normal;

    friend bool operator==(const Settings&, const Settings&) = default;
};

// Le dossier des réglages du système :
//   Windows : %APPDATA%\TransfertPhoto
//   macOS : ~/Library/Application Support/TransfertPhoto
//   Linux : $XDG_CONFIG_HOME/transfertphoto, à défaut ~/.config/transfertphoto
[[nodiscard]] std::filesystem::path settings_directory();
[[nodiscard]] std::filesystem::path settings_file();

// Une ligne « clé=valeur » par réglage, en UTF-8 ; « % », retour à la ligne
// et retour chariot s'écrivent %25, %0A, %0D pour qu'un chemin tienne sur
// sa ligne.
[[nodiscard]] std::string serialize_settings(const Settings& settings);

// Lit ce qu'il peut : une clé inconnue ou une ligne mal formée est ignorée,
// une valeur absente garde sa valeur par défaut.
[[nodiscard]] Settings parse_settings(std::string_view text);

// Les réglages du fichier, ou ceux par défaut s'il n'existe pas.
[[nodiscard]] Settings load_settings(const std::filesystem::path& file);

// Écrit sous un nom temporaire puis remplace : un arrêt brutal laisse l'ancien
// fichier entier.
[[nodiscard]] std::error_code save_settings(const std::filesystem::path& file, const Settings& settings);

} // namespace transfertphoto
