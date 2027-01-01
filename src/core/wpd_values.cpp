#include "core/wpd_values.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace transfertphoto {
namespace {

std::string upper(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
    return result;
}

// « USB\VID_18D1&PID_4EE2\28021FDH2000AB » en ses trois parties.
struct InstanceId {
    std::string bus;
    std::string device;
    std::string instance;
};

std::optional<InstanceId> split(std::string_view text)
{
    const auto first = text.find('\\');
    const auto last = text.rfind('\\');
    if (first == std::string_view::npos || first == last || last + 1 == text.size())
        return std::nullopt;
    return InstanceId{upper(text.substr(0, first)), upper(text.substr(first + 1, last - first - 1)),
                      std::string(text.substr(last + 1))};
}

} // namespace

std::optional<WpdIdentity> wpd_identity(const std::vector<std::string>& devices)
{
    if (devices.empty())
        return std::nullopt;
    auto device = split(devices.front());
    if (!device)
        return std::nullopt;
    // Les volumes amovibles, que ce service de Windows déguise en appareils.
    if (device->bus == "WPDBUSENUMROOT" || (device->bus == "SWD" && device->device == "WPDBUSENUM"))
        return std::nullopt;

    std::string whole = devices.front();
    // Une fonction parmi d'autres : l'appareil lui-même est au-dessus.
    if (device->bus == "USB" && device->device.find("&MI_") != std::string::npos && devices.size() > 1) {
        if (auto parent = split(devices[1]); parent && parent->bus == "USB") {
            device = std::move(parent);
            whole = devices[1];
        }
    }
    // Sans numéro de série, Windows compose le sien d'après le port, avec des
    // « & » : l'appareil ne se reconnaît alors qu'au même endroit.
    if (device->bus == "USB" && device->instance.find('&') == std::string::npos)
        return WpdIdentity{"usb:" + device->device.substr(0, device->device.find('&')) + ':'
                               + upper(device->instance),
                           device->instance};
    return WpdIdentity{upper(whole), {}};
}

bool is_apple_device(std::string_view id)
{
    // « usb:VID_05AC:… », ou « USB\VID_05AC&PID_… » sans numéro de série. Le
    // reste de l'identifiant est libre : je ne regarde que le début.
    return id.starts_with("usb:VID_05AC:") || id.starts_with("USB\\VID_05AC&");
}

std::optional<LocalDateTime> from_variant_date(double days)
{
    // Du 1er janvier 1900 à la fin de 9999.
    if (!std::isfinite(days) || days < 2.0 || days >= 2'958'466.0)
        return std::nullopt;
    constexpr std::int64_t days_to_1970 = 25'569;
    const auto seconds = static_cast<std::int64_t>(std::llround(days * 86'400.0)) - days_to_1970 * 86'400;
    return utc_from_unix_seconds(seconds);
}

} // namespace transfertphoto
