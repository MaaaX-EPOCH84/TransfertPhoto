#include "core/device.hpp"

#if defined(__linux__)
#include "core/gvfs_devices.hpp"
#elif defined(_WIN32)
#include "core/wpd_devices.hpp"
#elif defined(__APPLE__)
#include "core/icc_devices.hpp"
#endif

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <utility>

namespace transfertphoto {

std::vector<DeviceInfo> devices_to_show(const std::vector<ConnectedDevice>& found)
{
    std::vector<DeviceInfo> devices;
    for (const auto& one : found) {
        if (std::ranges::find(devices, one.info.id, &DeviceInfo::id) != devices.end())
            continue;
        auto info = one.info;
        const bool shared_name = std::ranges::any_of(found, [&](const ConnectedDevice& other) {
            return other.info.name == one.info.name && other.info.id != one.info.id;
        });
        const auto& tail = one.serial.empty() ? one.info.id : one.serial;
        if (shared_name)
            info.name += " (…" + tail.substr(tail.size() - std::min<std::size_t>(4, tail.size())) + ")";
        devices.push_back(std::move(info));
    }
    std::ranges::sort(devices, [](const DeviceInfo& a, const DeviceInfo& b) {
        return std::tie(a.name, a.id) < std::tie(b.name, b.id);
    });
    return devices;
}

std::unique_ptr<DeviceCatalog> system_device_catalog()
{
#if defined(__linux__)
    return std::make_unique<GvfsCatalog>();
#elif defined(_WIN32)
    return std::make_unique<WpdCatalog>();
#elif defined(__APPLE__)
    return std::make_unique<IccCatalog>();
#else
    return nullptr;
#endif
}

} // namespace transfertphoto
