#pragma once

#include "core/rgb_image.hpp"
#include "core/source.hpp"

#include <cstdint>
#include <stop_token>
#include <string_view>

namespace transfertphoto {

// Une photo HEIF (HEIC, HEIF, .hif) décodée par libheif, lue par la source,
// par plages : rien n'exige un chemin local.
//
// Avec min_thumbnail_side, la plus petite vignette intégrée dont le grand
// côté l'atteint passe avant l'image entière ; 0 : toujours l'image entière.
// Les transformations du fichier (irot, imir, clap) sont appliquées par
// libheif : l'orientation EXIF, qui dit la même chose, ne s'applique pas en
// plus. Un HEIF de 10 bits ou plus est ramené à 8, la transparence posée sur
// du blanc. Réduite pour que son grand côté tienne dans max_side (0 : taille
// réelle), jamais agrandie.
//
// Une image vide si rien ne se décode, si la source lâche ou si stop est
// demandé ; ne lève jamais.
[[nodiscard]] RgbImage decode_heif(Source& source, std::string_view relative_path, std::uint64_t size,
                                   unsigned max_side, unsigned min_thumbnail_side = 0,
                                   std::stop_token stop = {}) noexcept;

} // namespace transfertphoto
