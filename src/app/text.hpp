#pragma once

#include <wx/string.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace transfertphoto::app {

// Les libellés sont écrits en UTF-8 dans les sources. wxString(const char*)
// les lirait dans la page de codes du système, ce qui sous Windows abîme
// chaque accent : tout libellé passe par ici.
inline wxString fr(std::string_view text)
{
    return wxString::FromUTF8(text.data(), text.size());
}

inline std::string utf8(const wxString& text)
{
    return text.utf8_string();
}

// D'un chemin choisi dans la fenêtre au chemin du système, sans passer par
// une page de codes.
inline std::filesystem::path to_path(const wxString& text)
{
#ifdef _WIN32
    return std::filesystem::path(text.ToStdWstring());
#else
    const auto bytes = text.utf8_string();
    return std::filesystem::path(std::u8string(bytes.begin(), bytes.end()));
#endif
}

inline wxString from_path(const std::filesystem::path& path)
{
#ifdef _WIN32
    return wxString(path.wstring());
#else
    const auto bytes = path.u8string();
    return wxString::FromUTF8(reinterpret_cast<const char*>(bytes.data()), bytes.size());
#endif
}

// « 12,3 Go », à la française.
wxString human_bytes(std::uint64_t bytes);

} // namespace transfertphoto::app
