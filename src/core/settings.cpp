#include "core/settings.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace transfertphoto {
namespace {

std::string encode(std::string_view value)
{
    std::string encoded;
    for (const char c : value) {
        if (c == '%')
            encoded += "%25";
        else if (c == '\n')
            encoded += "%0A";
        else if (c == '\r')
            encoded += "%0D";
        else
            encoded += c;
    }
    return encoded;
}

std::string decode(std::string_view value)
{
    std::string decoded;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const auto code = value.substr(i + 1, 2);
            if (code == "25" || code == "0A" || code == "0D") {
                decoded += code == "25" ? '%' : code == "0A" ? '\n' : '\r';
                i += 2;
                continue;
            }
        }
        decoded += value[i];
    }
    return decoded;
}

std::string_view yes_no(bool value)
{
    return value ? "oui" : "non";
}

std::string_view strictness_name(SeriesStrictness strictness)
{
    switch (strictness) {
    case SeriesStrictness::strict:
        return "stricte";
    case SeriesStrictness::wide:
        return "large";
    case SeriesStrictness::normal:
        break;
    }
    return "normale";
}

} // namespace

fs::path settings_directory()
{
#if defined(_WIN32)
    std::wstring roaming(32'767, L'\0');
    const DWORD length = ::GetEnvironmentVariableW(L"APPDATA", roaming.data(), static_cast<DWORD>(roaming.size()));
    if (length > 0 && length < roaming.size()) {
        roaming.resize(length);
        return fs::path(roaming) / "TransfertPhoto";
    }
    return fs::temp_directory_path() / "TransfertPhoto";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "/tmp") / "Library" / "Application Support" / "TransfertPhoto";
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME"); config != nullptr && *config == '/')
        return fs::path(config) / "transfertphoto";
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "/tmp") / ".config" / "transfertphoto";
#endif
}

fs::path settings_file()
{
    return settings_directory() / "reglages.ini";
}

std::string serialize_settings(const Settings& settings)
{
    std::string text = "# TransfertPhoto — réglages repris au lancement suivant\n";
    text += "source=" + encode(settings.source) + "\n";
    if (settings.source_device) {
        text += "appareil=" + encode(settings.source_device->id) + "\n";
        text += "appareil_nom=" + encode(settings.source_device->name) + "\n";
    }
    text += "destination=" + encode(settings.destination) + "\n";
    text += std::string("mode=") + (settings.mode == TransferMode::move ? "deplacement" : "copie") + "\n";
    text += "classement=" + std::string(yes_no(settings.sort_by_date)) + "\n";
    text += "relecture=" + std::string(yes_no(settings.verify_copies)) + "\n";
    text += "series=" + std::string(strictness_name(settings.series)) + "\n";
    return text;
}

Settings parse_settings(std::string_view text)
{
    Settings settings;
    DeviceInfo device;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line.front() == '#')
            continue;
        const auto equal = line.find('=');
        if (equal == std::string_view::npos)
            continue;
        const auto key = line.substr(0, equal);
        const auto value = line.substr(equal + 1);
        if (key == "source") {
            settings.source = decode(value);
        } else if (key == "appareil") {
            device.id = decode(value);
        } else if (key == "appareil_nom") {
            device.name = decode(value);
        } else if (key == "destination") {
            settings.destination = decode(value);
        } else if (key == "mode") {
            if (value == "deplacement")
                settings.mode = TransferMode::move;
            else if (value == "copie")
                settings.mode = TransferMode::copy;
        } else if (key == "classement" || key == "relecture") {
            auto& flag = key == "classement" ? settings.sort_by_date : settings.verify_copies;
            if (value == "oui")
                flag = true;
            else if (value == "non")
                flag = false;
        } else if (key == "series") {
            for (const auto strictness : {SeriesStrictness::strict, SeriesStrictness::normal, SeriesStrictness::wide})
                if (value == strictness_name(strictness))
                    settings.series = strictness;
        }
    }
    // Un nom seul ne désigne aucun appareil.
    if (!device.id.empty())
        settings.source_device = std::move(device);
    return settings;
}

Settings load_settings(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return {};
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return parse_settings(text);
}

std::error_code save_settings(const fs::path& file, const Settings& settings)
{
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    if (error)
        return error;
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << serialize_settings(settings);
        output.close();
        if (!output) {
            std::error_code ignored;
            fs::remove(temporary, ignored);
            return std::make_error_code(std::errc::io_error);
        }
    }
    fs::rename(temporary, file, error);
    if (error) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
    }
    return error;
}

} // namespace transfertphoto
