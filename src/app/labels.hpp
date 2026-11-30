#pragma once

#include "core/dating.hpp"
#include "core/duplicate_decisions.hpp"
#include "core/implausible_date.hpp"

#include <wx/string.h>

namespace transfertphoto::app {

// « 25/12/2023 18:04 », ou le jour seul quand l'heure n'est pas connue.
[[nodiscard]] wxString date_text(const DateCandidate& date);
// « métadonnées », « nom », « modification ».
[[nodiscard]] wxString origin_text(DateOrigin origin);
// Pourquoi une date est invraisemblable, en clair.
[[nodiscard]] wxString implausible_text(unsigned reasons);

// Les libellés des choix devant un doublon ou une date.
[[nodiscard]] wxString choice_text(BetweenChoice choice);
[[nodiscard]] wxString choice_text(WithinSourceChoice choice, TransferMode mode);
[[nodiscard]] wxString choice_text(WithinDestinationChoice choice);

} // namespace transfertphoto::app
