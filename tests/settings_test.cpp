#include "core/settings.hpp"

#include "test_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>

// Noms de tests sans accents : voir version_test.cpp.

namespace fs = std::filesystem;
using namespace transfertphoto;
using test_support::TempDir;
using test_support::write_file;

TEST_CASE("les reglages se relisent tels qu'ils ont ete ecrits")
{
    Settings settings;
    settings.source = "/media/max/EOS_DIGITAL";
    settings.destination = "/home/max/Photos d'été/a=b";
    settings.mode = TransferMode::move;
    settings.sort_by_date = false;
    settings.verify_copies = true;
    settings.series = SeriesStrictness::wide;
    CHECK(parse_settings(serialize_settings(settings)) == settings);
}

TEST_CASE("l'appareil choisi se retrouve par son identite, a cote du dossier")
{
    Settings settings;
    settings.source = "/media/max/EOS_DIGITAL";
    settings.source_device = DeviceInfo{"serie=00%0A8\n1", "iPhone de Zoé"};
    CHECK(parse_settings(serialize_settings(settings)) == settings);

    CHECK_FALSE(parse_settings(serialize_settings(Settings{})).source_device);
    // Un nom sans identité ne désigne rien ; une identité sans nom suffit.
    CHECK_FALSE(parse_settings("appareil_nom=Pixel\n").source_device);
    CHECK(parse_settings("appareil=abc\n").source_device == DeviceInfo{"abc", ""});
}

TEST_CASE("chaque cran des series se relit tel qu'il a ete ecrit")
{
    for (const auto strictness : {SeriesStrictness::strict, SeriesStrictness::normal, SeriesStrictness::wide}) {
        Settings settings;
        settings.series = strictness;
        CHECK(parse_settings(serialize_settings(settings)).series == strictness);
    }
    CHECK(serialize_settings(Settings{}).find("series=normale\n") != std::string::npos);
    CHECK(parse_settings("series=stricte\n").series == SeriesStrictness::strict);
    CHECK(parse_settings("series=large\n").series == SeriesStrictness::wide);
}

TEST_CASE("pourcent, retour a la ligne et retour chariot tiennent sur leur ligne")
{
    Settings settings;
    settings.source = "a%0Ab\nc\rd%";
    const auto text = serialize_settings(settings);
    CHECK(text.find("source=a%250Ab%0Ac%0Dd%25\n") != std::string::npos);
    CHECK(parse_settings(text).source == settings.source);
}

TEST_CASE("par defaut : copie, classement par date, sans relecture, series normales")
{
    const Settings settings = parse_settings("");
    CHECK(settings.source.empty());
    CHECK(settings.mode == TransferMode::copy);
    CHECK(settings.sort_by_date);
    CHECK_FALSE(settings.verify_copies);
    CHECK(settings.series == SeriesStrictness::normal);
}

TEST_CASE("une ligne inconnue ou mal formee est ignoree")
{
    const auto settings = parse_settings("# commentaire\r\n"
                                         "inconnue=1\r\n"
                                         "sans egal\r\n"
                                         "mode=n'importe quoi\r\n"
                                         "classement=peut-etre\r\n"
                                         "series=Large\r\n"
                                         "destination=C:\\Users\\Max\\Photos\r\n");
    CHECK(settings.destination == "C:\\Users\\Max\\Photos");
    CHECK(settings.mode == TransferMode::copy);
    CHECK(settings.sort_by_date);
    CHECK(settings.series == SeriesStrictness::normal);
}

TEST_CASE("les reglages s'enregistrent sans laisser de fichier temporaire")
{
    TempDir root;
    const auto file = root.path() / "transfertphoto" / "reglages.ini";
    CHECK(load_settings(file) == Settings{});

    Settings first;
    first.destination = "/une";
    REQUIRE_FALSE(save_settings(file, first));
    Settings second;
    second.destination = "/deux";
    second.mode = TransferMode::move;
    REQUIRE_FALSE(save_settings(file, second));
    CHECK(load_settings(file) == second);
    CHECK_FALSE(fs::exists(fs::path(file) += ".tmp"));
}

#if defined(__linux__)
TEST_CASE("le dossier des reglages suit XDG_CONFIG_HOME")
{
    const char* saved = std::getenv("XDG_CONFIG_HOME");
    const std::optional<std::string> previous = saved ? std::optional<std::string>(saved) : std::nullopt;
    setenv("XDG_CONFIG_HOME", "/var/tmp/config", 1);
    CHECK(settings_file() == fs::path("/var/tmp/config/transfertphoto/reglages.ini"));
    unsetenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    CHECK(settings_directory() == fs::path(home != nullptr ? home : "/tmp") / ".config" / "transfertphoto");
    if (previous)
        setenv("XDG_CONFIG_HOME", previous->c_str(), 1);
}
#endif
