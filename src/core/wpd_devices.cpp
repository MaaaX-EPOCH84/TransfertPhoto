#define INITGUID // voir wpd_session.cpp
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <objbase.h>
#include <portabledevice.h>
#include <portabledeviceapi.h>
#include <wrl/client.h>

#include "core/wpd_devices.hpp"

#include "core/object_source.hpp"
#include "core/wpd_values.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace transfertphoto {
namespace {

std::string instance_of(DEVINST device)
{
    std::array<wchar_t, MAX_DEVICE_ID_LEN + 1> id{};
    if (::CM_Get_Device_IDW(device, id.data(), static_cast<ULONG>(id.size()), 0) != CR_SUCCESS)
        return {};
    return to_utf8(id.data());
}

// L'appareil derrière une interface, puis son parent.
std::vector<std::string> instances_of(const std::wstring& interface_name)
{
    std::array<wchar_t, MAX_DEVICE_ID_LEN + 1> id{};
    DEVPROPTYPE type = 0;
    auto size = static_cast<ULONG>(sizeof(id));
    if (::CM_Get_Device_Interface_PropertyW(interface_name.c_str(), &DEVPKEY_Device_InstanceId, &type,
                                            reinterpret_cast<PBYTE>(id.data()), &size, 0)
            != CR_SUCCESS
        || type != DEVPROP_TYPE_STRING)
        return {};

    std::vector<std::string> instances{to_utf8(id.data())};
    DEVINST device = 0;
    DEVINST parent = 0;
    if (::CM_Locate_DevNodeW(&device, id.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS
        && ::CM_Get_Parent(&parent, device, 0) == CR_SUCCESS) {
        if (auto above = instance_of(parent); !above.empty())
            instances.push_back(std::move(above));
    }
    return instances;
}

// Un des noms que garde Windows : le premier appel donne sa longueur.
template <typename Get>
std::string name_from(Get get)
{
    DWORD size = 0;
    (void)get(nullptr, &size);
    if (size == 0)
        return {};
    std::wstring name(size, L'\0');
    if (FAILED(get(name.data(), &size)))
        return {};
    return to_utf8(name.c_str());
}

ComPtr<IPortableDeviceValues> client_information()
{
    ComPtr<IPortableDeviceValues> client;
    if (FAILED(::CoCreateInstance(__uuidof(PortableDeviceValues), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(client.GetAddressOf()))))
        return nullptr;
    // Facultatif : un échec ici n'empêche pas d'ouvrir.
    (void)client->SetStringValue(WPD_CLIENT_NAME, L"TransfertPhoto");
    (void)client->SetUnsignedIntegerValue(WPD_CLIENT_SECURITY_QUALITY_OF_SERVICE, SECURITY_IMPERSONATION);
    return client;
}

class WpdConnector final : public DeviceConnector {
public:
    explicit WpdConnector(std::string id) : id_(std::move(id)) {}

    bool is_present() const override { return interface_name().has_value(); }

    std::shared_ptr<DeviceSession> connect() override
    {
        const auto name = interface_name();
        if (!name)
            return nullptr;
        const auto client = client_information();
        ComPtr<IPortableDevice> device;
        if (!client
            || FAILED(::CoCreateInstance(__uuidof(PortableDeviceFTM), nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(device.GetAddressOf()))))
            return nullptr;
        auto result = device->Open(name->c_str(), client.Get());
        if (result == E_ACCESSDENIED) {
            // Un administrateur a pu n'autoriser que la lecture.
            (void)client->SetUnsignedIntegerValue(WPD_CLIENT_DESIRED_ACCESS, GENERIC_READ);
            result = device->Open(name->c_str(), client.Get());
        }
        return SUCCEEDED(result) ? make_wpd_session(*device.Get()) : nullptr;
    }

private:
    // Son nom Plug and Play change avec le port et le mode USB : je le cherche
    // chaque fois à partir de l'identité.
    std::optional<std::wstring> interface_name() const
    {
        for (auto& device : present_devices(GUID_DEVINTERFACE_WPD)) {
            if (const auto identity = wpd_identity(device.instances); identity && identity->id == id_)
                return std::move(device.interface_name);
        }
        return std::nullopt;
    }

    ComRuntime com_;
    std::string id_;
};

} // namespace

std::vector<PresentDevice> present_devices(const GUID& interface_class)
{
    GUID wanted = interface_class;
    std::vector<wchar_t> names;
    // Un appareil branché entre les deux appels allonge la liste.
    for (CONFIGRET result = CR_BUFFER_SMALL; result == CR_BUFFER_SMALL;) {
        ULONG size = 0;
        if (::CM_Get_Device_Interface_List_SizeW(&size, &wanted, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
            != CR_SUCCESS)
            return {};
        names.assign(std::max<std::size_t>(size, 1), L'\0');
        result = ::CM_Get_Device_Interface_ListW(&wanted, nullptr, names.data(), static_cast<ULONG>(names.size()),
                                                 CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (result != CR_SUCCESS && result != CR_BUFFER_SMALL)
            return {};
    }

    // Des chaînes à la suite, chacune finie par un zéro, la dernière vide.
    std::vector<PresentDevice> devices;
    for (std::wstring_view rest(names.data(), names.size()); !rest.empty() && rest.front() != L'\0';) {
        const auto end = std::min(rest.find(L'\0'), rest.size());
        std::wstring name(rest.substr(0, end));
        rest.remove_prefix(std::min(end + 1, rest.size()));
        if (auto instances = instances_of(name); !instances.empty())
            devices.push_back({std::move(name), std::move(instances)});
    }
    return devices;
}

std::vector<DeviceInfo> WpdCatalog::connected()
{
    struct Found {
        DeviceInfo info;
        std::string serial;
    };
    std::vector<Found> found;
    std::map<std::wstring, Known> known;
    ComPtr<IPortableDeviceManager> manager;

    for (const auto& device : present_devices(GUID_DEVINTERFACE_WPD)) {
        const auto identity = wpd_identity(device.instances);
        if (!identity)
            continue;
        const auto* path = device.interface_name.c_str();
        auto& details = known[device.interface_name];
        if (const auto before = known_.find(device.interface_name);
            before != known_.end() && !before->second.name.empty()) {
            details = before->second;
        } else if (manager
                   || SUCCEEDED(::CoCreateInstance(__uuidof(PortableDeviceManager), nullptr, CLSCTX_INPROC_SERVER,
                                                   IID_PPV_ARGS(manager.GetAddressOf())))) {
            details.name = name_from(
                [&](wchar_t* text, DWORD* size) { return manager->GetDeviceFriendlyName(path, text, size); });
            if (details.name.empty())
                details.name = name_from(
                    [&](wchar_t* text, DWORD* size) { return manager->GetDeviceDescription(path, text, size); });
            DWORD flag = 0;
            DWORD size = sizeof(flag);
            DWORD type = 0;
            details.mass_storage = SUCCEEDED(manager->GetDeviceProperty(path, PORTABLE_DEVICE_IS_MASS_STORAGE,
                                                                        reinterpret_cast<BYTE*>(&flag), &size, &type))
                                   && type == REG_DWORD && flag != 0;
        }
        // Un téléphone peut offrir deux interfaces ; une seule entrée suffit.
        const bool twice = std::ranges::any_of(found, [&](const Found& other) { return other.info.id == identity->id; });
        if (!details.mass_storage && !twice)
            found.push_back({{identity->id, details.name.empty() ? "Téléphone ou appareil photo" : details.name},
                             identity->serial});
    }
    known_ = std::move(known);

    std::vector<DeviceInfo> devices;
    for (const auto& one : found) {
        auto info = one.info;
        // Deux appareils du même nom : la fin de leur numéro de série les
        // distingue.
        const auto same_name =
            std::ranges::count_if(found, [&](const Found& other) { return other.info.name == one.info.name; });
        const auto& tail = one.serial.empty() ? one.info.id : one.serial;
        if (same_name > 1)
            info.name += " (…" + tail.substr(tail.size() - std::min<std::size_t>(4, tail.size())) + ")";
        devices.push_back(std::move(info));
    }
    std::ranges::sort(devices, [](const DeviceInfo& a, const DeviceInfo& b) {
        return std::tie(a.name, a.id) < std::tie(b.name, b.id);
    });
    return devices;
}

std::unique_ptr<Source> WpdCatalog::open(const DeviceInfo& device)
{
    return std::make_unique<ObjectSource>(std::make_unique<WpdConnector>(device.id), device.name);
}

} // namespace transfertphoto
