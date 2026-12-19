#pragma once

#include "core/series.hpp"

#include <cstddef>
#include <functional>
#include <vector>

class wxWindow;

namespace transfertphoto::app {

class ThumbnailGrid;

// Les séries, une à la fois, de la première à la dernière : toutes leurs
// prises de vue côte à côte, chacune à cocher pour la garder. La case est la
// sélection de la grille elle-même : décochée, la photo reste sur la source.
// Une paire RAW + JPEG n'a qu'une case, pour ses deux fichiers.
//
// Les séries sont celles du moment où la vue s'ouvre : des empreintes qui
// arrivent ensuite ne les changent pas sous les yeux. Ouverte sur la série
// first ; rend la dernière montrée. open montre une photo en grand.
std::size_t show_series(wxWindow* parent, std::vector<PhotoSeries> series, std::size_t first, ThumbnailGrid& grid,
                        const std::function<void(wxWindow* parent, std::size_t index)>& open);

} // namespace transfertphoto::app
