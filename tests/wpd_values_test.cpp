#include "core/wpd_values.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <vector>

// Noms de tests sans accents : voir version_test.cpp.
//
// Identifiants écrits d'après la forme que documente Microsoft ; aucun
// appareil réel n'a servi à les relever.

using transfertphoto::from_variant_date;
using transfertphoto::is_apple_device;
using transfertphoto::LocalDateTime;
using transfertphoto::wpd_identity;

TEST_CASE("un appareil Windows se reconnait a son numero de serie")
{
    const auto alone = wpd_identity({R"(USB\VID_18D1&PID_4EE1\28021FDH2000AB)", R"(USB\ROOT_HUB30\4&1A2B&0&0)"});
    REQUIRE(alone);
    CHECK(alone->serial == "28021FDH2000AB");

    // Le même en débogage : une fonction parmi d'autres, un autre modèle.
    const auto composite =
        wpd_identity({R"(USB\VID_18D1&PID_4EE2&MI_00\6&2F3A&0&0000)", R"(USB\VID_18D1&PID_4EE2\28021FDH2000AB)"});
    REQUIRE(composite);
    CHECK(composite->id == alone->id);
    CHECK(composite->serial == alone->serial);

    CHECK(wpd_identity({R"(usb\vid_18d1&pid_4ee1\28021fdh2000ab)"})->id == alone->id);
    CHECK(wpd_identity({R"(USB\VID_18D1&PID_4EE1\28021FDH2000AC)"})->id != alone->id);
    CHECK(wpd_identity({R"(USB\VID_04E8&PID_4EE1\28021FDH2000AB)"})->id != alone->id);
}

TEST_CASE("sans numero de serie un appareil Windows tient a son port")
{
    const auto here = wpd_identity({R"(USB\VID_04A9&PID_3218\5&1C3E&0&2)", R"(USB\ROOT_HUB30\4&1A2B&0&0)"});
    const auto there = wpd_identity({R"(USB\VID_04A9&PID_3218\5&1C3E&0&3)"});
    REQUIRE(here);
    REQUIRE(there);
    CHECK(here->serial.empty());
    CHECK(here->id != there->id);

    // Le numéro de série d'un concentrateur n'est pas celui de l'appareil.
    const auto behind_hub = wpd_identity({R"(USB\VID_04A9&PID_3218\6&77&0&1)", R"(USB\VID_05E3&PID_0610\HUB123)"});
    REQUIRE(behind_hub);
    CHECK(behind_hub->serial.empty());
}

TEST_CASE("un iPhone se reconnait sous Windows, avec ou sans numero de serie")
{
    const auto apple = [](const std::vector<std::string>& devices) {
        const auto identity = wpd_identity(devices);
        REQUIRE(identity);
        return is_apple_device(identity->id);
    };
    CHECK(apple({R"(USB\VID_05AC&PID_12A8&MI_00\6&2F3A&0&0000)", R"(USB\VID_05AC&PID_12A8\000080300012ABCD)"}));
    CHECK(apple({R"(usb\vid_05ac&pid_12a8\000080300012abcd)"}));
    CHECK(apple({R"(USB\VID_05AC&PID_12A8\5&1C3E&0&2)"}));
    CHECK_FALSE(apple({R"(USB\VID_18D1&PID_4EE1\28021FDH2000AB)"}));
    // « 05AC » ailleurs que chez le fabricant ne fait pas un iPhone.
    CHECK_FALSE(apple({R"(USB\VID_18D1&PID_05AC\VID_05AC)"}));
    CHECK_FALSE(apple({R"(SWD\DAFUPNPPROVIDER\uuid:VID_05AC&1)"}));
    CHECK_FALSE(is_apple_device(""));
}

TEST_CASE("un appareil Windows sans USB garde son identifiant entier")
{
    const auto network = wpd_identity({R"(SWD\DAFUPNPPROVIDER\uuid:1234)", R"(HTREE\ROOT\0)"});
    REQUIRE(network);
    CHECK(network->id == R"(SWD\DAFUPNPPROVIDER\UUID:1234)");
    CHECK(network->serial.empty());
}

TEST_CASE("une cle ou une carte n'est pas un appareil Windows")
{
    CHECK_FALSE(wpd_identity(
        {R"(SWD\WPDBUSENUM\_??_USBSTOR#DISK&VEN_GENERIC&PROD_SD#058F63666435&0#{53F56307-B6BF-11D0-94F2-00A0C91EFB8B})"}));
    CHECK_FALSE(wpd_identity({R"(WPDBUSENUMROOT\UMB\2&37C186B&0&STORAGE#VOLUME#_??_USBSTOR#DISK)"}));
}

TEST_CASE("un identifiant Windows illisible ne donne rien")
{
    CHECK_FALSE(wpd_identity({}));
    CHECK_FALSE(wpd_identity({""}));
    CHECK_FALSE(wpd_identity({"USB"}));
    CHECK_FALSE(wpd_identity({R"(USB\VID_18D1)"}));
    CHECK_FALSE(wpd_identity({R"(USB\VID_18D1\)"}));
}

TEST_CASE("une date de Windows se compte en jours")
{
    CHECK(from_variant_date(25'569.0) == LocalDateTime{1970, 1, 1, 0, 0, 0, 0});
    // Exemples de la documentation de VARIANT : le 1er janvier 1900 vaut 2.
    CHECK(from_variant_date(2.0) == LocalDateTime{1900, 1, 1, 0, 0, 0, 0});
    CHECK(from_variant_date(45'487.0 + 9.5 / 24) == LocalDateTime{2024, 7, 14, 9, 30, 0, 0});
    // Une seconde ne tombe pas juste dans une fraction de jour.
    for (unsigned second = 0; second < 60; ++second)
        CHECK(from_variant_date(45'487.0 + (34'200.0 + second) / 86'400) == LocalDateTime{2024, 7, 14, 9, 30, second, 0});
}

TEST_CASE("une date de Windows hors du calendrier ne donne rien")
{
    CHECK_FALSE(from_variant_date(0.0));
    CHECK_FALSE(from_variant_date(-657'434.0));
    CHECK_FALSE(from_variant_date(3'000'000.0));
    CHECK_FALSE(from_variant_date(std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(from_variant_date(std::numeric_limits<double>::infinity()));
}
