#pragma once

#include "core/rgb_image.hpp"
#include "core/source.hpp"

#include <cstdint>
#include <stop_token>
#include <string_view>

namespace transfertphoto {

// L'image qui sert d'aperçu à une vidéo : l'image-clé qui suit 3 s, ou qui
// suit la moitié de la durée pour une vidéo de moins de 3 s ; à défaut
// d'image-clé après ce point, la dernière avant. Elle est décodée seule,
// sans le reste de son groupe d'images. Redressée selon la matrice
// d'affichage du conteneur, à ses proportions d'affichage (pixels non
// carrés compris), réduite pour que son grand côté tienne dans max_side
// (0 : taille réelle), jamais agrandie.
//
// Lit le fichier par la source, par plages : rien n'exige un chemin local.
// Une image vide si rien ne se décode, si la source lâche ou si stop est
// demandé ; ne lève jamais.
[[nodiscard]] RgbImage read_video_frame(Source& source, std::string_view relative_path, std::uint64_t size,
                                        unsigned max_side, std::stop_token stop = {}) noexcept;

} // namespace transfertphoto
