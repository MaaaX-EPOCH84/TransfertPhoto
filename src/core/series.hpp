#pragma once

#include "core/local_date_time.hpp"
#include "core/media_format.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace transfertphoto {

// Les trois crans de ressemblance offerts dans la fenêtre. Valeurs de départ,
// à régler sur de vraies rafales.
enum class SeriesStrictness { strict, normal, wide };

// Le seuil d'un cran, en bits différents sur 64.
[[nodiscard]] constexpr unsigned series_threshold(SeriesStrictness strictness) noexcept
{
    switch (strictness) {
    case SeriesStrictness::strict:
        return 6;
    case SeriesStrictness::wide:
        return 16;
    case SeriesStrictness::normal:
        break;
    }
    return 10;
}

// Une photo ou une vidéo du lot, telle que la voit la recherche des séries.
struct SeriesCandidate {
    std::string_view relative_path; // chemin de la source : UTF-8, séparé par « / »
    MediaFormat format;
    // La date retenue, après les choix sur les dates invraisemblables,
    // quelle qu'en soit l'origine : métadonnées, nom ou modification.
    LocalDateTime date;
    // Rien tant qu'elle n'est pas calculée, ou si l'image est illisible.
    std::optional<std::uint64_t> fingerprint;
};

// Une prise de vue : une photo, ou une paire RAW + JPEG comptée pour une.
struct SeriesShot {
    std::size_t photo;                  // indice dans la liste ; le JPEG d'une paire
    std::optional<std::size_t> raw;     // le RAW de la paire, s'il y en a un
};

// Des prises de vue qui se suivent et dont chacune ressemble à la précédente.
// Deux au moins, dans l'ordre de prise de vue.
struct PhotoSeries {
    std::vector<SeriesShot> shots;
};

// Les séries du lot. Les photos sont rangées par date, fraction de seconde
// comprise, puis par chemin ; une série commence quand deux photos qui se
// suivent se ressemblent (au plus threshold bits différents), et se prolonge
// tant que chaque photo ressemble à la précédente, quel que soit l'écart de
// temps. Une photo sans empreinte coupe la chaîne : une série ne change pas
// de forme quand une empreinte manquante arrive entre deux de ses photos.
//
// Les vidéos n'en font jamais partie. Un RAW et une autre photo de même nom,
// dans le même dossier (casse du nom ignorée), forment une paire : elle prend
// la date et l'empreinte de la photo, à défaut l'empreinte du RAW. Plusieurs
// candidats : le premier chemin de chaque sorte dans l'ordre des octets, les
// autres restent seuls.
//
// Séries rendues dans l'ordre de leur première prise de vue.
[[nodiscard]] std::vector<PhotoSeries> find_series(std::span<const SeriesCandidate> candidates,
                                                   unsigned threshold);

} // namespace transfertphoto
