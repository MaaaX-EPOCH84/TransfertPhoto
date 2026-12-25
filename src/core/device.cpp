#include "core/device.hpp"

#ifdef __linux__
#include "core/gvfs_devices.hpp"
#endif

namespace transfertphoto {

std::unique_ptr<DeviceCatalog> system_device_catalog()
{
#ifdef __linux__
    return std::make_unique<GvfsCatalog>();
#else
    return nullptr;
#endif
}

} // namespace transfertphoto
