#include "labels.hpp"

#include "text.hpp"

#include <cstdio>
#include <string>

namespace transfertphoto::app {

wxString date_text(const DateCandidate& date)
{
    char text[32];
    std::snprintf(text, sizeof text, "%02u/%02u/%04d %02u:%02u", date.value.day, date.value.month, date.value.year,
                  date.value.hour, date.value.minute);
    return fr(date.has_time ? std::string(text) : std::string(text).substr(0, 10));
}

wxString origin_text(DateOrigin origin)
{
    switch (origin) {
    case DateOrigin::metadata:
        return fr("métadonnées");
    case DateOrigin::file_name:
        return fr("nom");
    case DateOrigin::modification:
        return fr("modification");
    }
    return {};
}

wxString implausible_text(unsigned reasons)
{
    if (reasons & ImplausibleReason::future)
        return fr("dans le futur");
    if (reasons & ImplausibleReason::null_date)
        return fr("nulle");
    if (reasons & ImplausibleReason::known_origin)
        return fr("remise à zéro (horloge non réglée)");
    if (reasons & ImplausibleReason::early_group)
        return fr("bien antérieure au reste");
    return {};
}

wxString choice_text(BetweenChoice choice)
{
    switch (choice) {
    case BetweenChoice::skip:
        return fr("Ne pas la transférer de nouveau");
    case BetweenChoice::skip_and_delete_source:
        return fr("Ne pas la transférer, et la supprimer de la source");
    case BetweenChoice::transfer_renamed:
        return fr("La transférer quand même, sous un autre nom");
    }
    return {};
}

wxString choice_text(WithinSourceChoice choice, TransferMode mode)
{
    switch (choice) {
    case WithinSourceChoice::transfer_one:
        return mode == TransferMode::move ? fr("N'en transférer qu'une, et laisser les autres sur la source")
                                          : fr("N'en transférer qu'une");
    case WithinSourceChoice::transfer_one_delete_others:
        return fr("N'en transférer qu'une, et supprimer les autres de la source");
    case WithinSourceChoice::transfer_all:
        return fr("Les transférer toutes");
    }
    return {};
}

wxString choice_text(WithinDestinationChoice choice)
{
    switch (choice) {
    case WithinDestinationChoice::keep_one:
        return fr("N'en garder qu'une, et supprimer les autres de la destination");
    case WithinDestinationChoice::leave:
        return fr("Les laisser telles quelles");
    }
    return {};
}

// Espaces insécables dans les guillemets : ces textes passent à la ligne d'eux-mêmes
// dans une boîte de message, qui couperait juste après « .
wxString conversion_text(const wxString& device_name)
{
    return fr("«\u00a0") + device_name + fr("\u00a0» peut envoyer des copies JPEG à la place des photos d'origine.");
}

wxString keep_originals_text()
{
    // Les libellés d'Apple ont changé d'une version d'iOS à l'autre, et Photos a
    // rejoint « Apps » avec iOS 18 : je donne les deux.
    return fr("Pour l'éviter, sur l'appareil, ouvrir Réglages > Photos (ou Réglages > Apps > Photos), tout en bas, "
              "à «\u00a0Transfert vers Mac ou PC\u00a0».\n"
              "Y choisir «\u00a0Fichiers d'origine\u00a0» (ou «\u00a0Conserver les originaux\u00a0») au lieu "
              "d'«\u00a0Automatique\u00a0», puis analyser de nouveau.");
}

} // namespace transfertphoto::app
