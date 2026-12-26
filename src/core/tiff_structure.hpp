#pragma once

#include <cstdint>
#include <functional>

namespace transfertphoto {

// Rend présents en mémoire count octets du fichier à partir de offset, moins
// si la fin arrive avant, et en donne l'adresse ; nul si la plage est hors du
// fichier ou ne se lit pas.
using TiffLoad = std::function<const std::uint8_t*(std::uint64_t offset, std::uint64_t count)>;

// Au-delà, seul le début d'une valeur est demandé : c'est une table du capteur,
// ou un aperçu dont le début suffit à dire les dimensions et la date.
inline constexpr std::uint64_t tiff_value_limit = 128 * 1024;

// Demande à load ce qu'il faut pour lire les métadonnées d'un TIFF ou d'un RAW
// bâti dessus (DNG, CR2, NEF, ARW, ORF, RW2) : les répertoires, leurs valeurs,
// et la vignette du second répertoire. Pas les images, qui font l'essentiel
// du fichier.
//
// Faux si ce n'est pas un TIFF que je sais parcourir : le lire alors en entier.
bool load_tiff_structure(std::uint64_t file_size, const TiffLoad& load);

} // namespace transfertphoto
