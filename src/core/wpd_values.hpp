#pragma once

#include "core/local_date_time.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace transfertphoto {

// Ce que Windows dit d'un appareil, traduit. Rien ici n'appelle Windows, pour
// être éprouvé partout.

// Ce qui distingue un appareil d'un autre, le même à chaque branchement quand
// il a un numéro de série. Le nom Plug and Play le donne sans qu'il faille
// ouvrir l'appareil.
struct WpdIdentity {
    std::string id;
    std::string serial; // vide si l'appareil n'en a pas
};

// devices : l'identifiant d'instance de l'appareil, puis celui de son parent
// (« USB\VID_18D1&PID_4EE2&MI_00\6&2F3A&0&0000 », puis
// « USB\VID_18D1&PID_4EE2\28021FDH2000AB »). Un téléphone qui offre plusieurs
// fonctions a son numéro de série chez son parent. Le modèle (PID) n'entre
// pas dans l'identité : un téléphone Android en change avec son mode USB.
//
// Rien pour une clé, une carte ou un disque, que Windows présente aussi comme
// des appareils : ils se choisissent comme des dossiers.
[[nodiscard]] std::optional<WpdIdentity> wpd_identity(const std::vector<std::string>& devices);

// Vrai pour un iPhone ou un iPad, d'après l'id qu'a rendu wpd_identity() : le
// fabricant USB y est toujours, avec ou sans numéro de série.
[[nodiscard]] bool is_apple_device(std::string_view id);

// Une date au format VT_DATE : des jours depuis le 30 décembre 1899, l'heure
// en fraction. Rien si elle ne tient pas dans un calendrier.
[[nodiscard]] std::optional<LocalDateTime> from_variant_date(double days);

} // namespace transfertphoto
