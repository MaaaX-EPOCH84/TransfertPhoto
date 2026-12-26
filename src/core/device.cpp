#include "core/device.hpp"

#if defined(__linux__)
#include "core/gvfs_devices.hpp"
#elif defined(_WIN32)
#include "core/wpd_devices.hpp"
#endif

namespace transfertphoto {

std::unique_ptr<DeviceCatalog> system_device_catalog()
{
#if defined(__linux__)
    return std::make_unique<GvfsCatalog>();
#elif defined(_WIN32)
    return std::make_unique<WpdCatalog>();
#else
    return nullptr;
#endif
}

} // namespace transfertphoto
