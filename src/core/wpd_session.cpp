// Les identifiants et les clés de WPD se définissent dans ce fichier, plutôt
// que de venir d'une bibliothèque de plus.
#define INITGUID
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <portabledevice.h>
#include <portabledeviceapi.h>
#include <propidl.h>
#include <wrl/client.h>

#include "core/wpd_session.hpp"

#include "core/wpd_values.hpp"

#include <algorithm>
#include <array>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace transfertphoto {
namespace {

template <typename Interface>
HRESULT create(REFCLSID class_id, ComPtr<Interface>& object)
{
    return ::CoCreateInstance(class_id, nullptr, CLSCTX_INPROC_SERVER, __uuidof(Interface),
                              reinterpret_cast<void**>(object.ReleaseAndGetAddressOf()));
}

struct TaskMemory {
    void operator()(wchar_t* text) const { ::CoTaskMemFree(text); }
};
using TaskString = std::unique_ptr<wchar_t, TaskMemory>;

// Une valeur COM, libérée en sortie.
struct Variant {
    Variant() { ::PropVariantInit(&value); }
    ~Variant() { ::PropVariantClear(&value); }
    Variant(const Variant&) = delete;
    Variant& operator=(const Variant&) = delete;

    PROPVARIANT value;
};

// Une erreur de Windows, telle que COM la rend. HRESULT_FROM_WIN32 peut être
// une fonction, dont un case ne veut pas.
constexpr HRESULT win32(unsigned code)
{
    return static_cast<HRESULT>(0x80070000U | code);
}

// Les réponses MTP que WPD rend telles quelles : 0x8004, puis leur code.
constexpr HRESULT mtp(unsigned code)
{
    return static_cast<HRESULT>(0x80040000U | code);
}

std::error_code to_error(HRESULT result)
{
    if (SUCCEEDED(result))
        return {};
    switch (result) {
    case E_WPD_DEVICE_NOT_OPEN:
    case win32(ERROR_DEVICE_NOT_CONNECTED):
        return std::make_error_code(std::errc::no_such_device);
    case win32(ERROR_NOT_FOUND):
    case win32(ERROR_FILE_NOT_FOUND):
    case mtp(0x2009): // cet objet n'existe pas
        return std::make_error_code(std::errc::no_such_file_or_directory);
    default:
        break;
    }
    if (HRESULT_FACILITY(result) == FACILITY_WIN32)
        return {HRESULT_CODE(result), std::system_category()};
    return {static_cast<int>(result), std::system_category()};
}

// Les mêmes, pour une suppression : ce que l'appareil n'admet pas.
std::error_code to_deletion_error(HRESULT result)
{
    switch (result) {
    case E_ACCESSDENIED:
    case E_NOTIMPL:
    case win32(ERROR_NOT_SUPPORTED):
    case win32(ERROR_WRITE_PROTECT):
    case mtp(0x2005): // opération inconnue
    case mtp(0x200D): // objet protégé
    case mtp(0x200E): // mémoire en lecture seule
    case mtp(0x200F): // accès refusé
        return std::make_error_code(std::errc::operation_not_supported);
    default:
        return to_error(result);
    }
}

std::string text_of(IPortableDeviceValues& values, REFPROPERTYKEY key)
{
    LPWSTR text = nullptr;
    if (FAILED(values.GetStringValue(key, &text)))
        return {};
    const TaskString owned(text);
    return text != nullptr ? to_utf8(text) : std::string();
}

GUID guid_of(IPortableDeviceValues& values, REFPROPERTYKEY key)
{
    GUID guid{};
    return SUCCEEDED(values.GetGuidValue(key, &guid)) ? guid : GUID{};
}

bool flag_of(IPortableDeviceValues& values, REFPROPERTYKEY key)
{
    BOOL flag = FALSE;
    return SUCCEEDED(values.GetBoolValue(key, &flag)) && flag != FALSE;
}

std::optional<std::chrono::system_clock::time_point> date_of(IPortableDeviceValues& values, REFPROPERTYKEY key)
{
    Variant date;
    if (FAILED(values.GetValue(key, &date.value)) || date.value.vt != VT_DATE)
        return std::nullopt;
    // L'heure que montrait l'appareil, sans fuseau : je la prends pour celle de
    // cette machine, comme la date d'une photo.
    const auto local = from_variant_date(date.value.date);
    if (!local)
        return std::nullopt;
    return std::chrono::system_clock::time_point(std::chrono::seconds(unix_seconds_from_local(*local)));
}

// Un objet, et s'il est une mémoire.
struct ReadObject {
    DeviceObject object;
    bool storage = false;
};

class WpdSession final : public DeviceSession, public std::enable_shared_from_this<WpdSession> {
public:
    // Faux si l'appareil refuse.
    bool open_content(IPortableDevice& device)
    {
        device_ = &device;
        return SUCCEEDED(device_->Content(content_.GetAddressOf()))
               && SUCCEEDED(content_->Properties(properties_.GetAddressOf()))
               && SUCCEEDED(content_->Transfer(resources_.GetAddressOf()));
    }

    void children(std::string_view id, const std::function<bool(DeviceObject)>& on_object,
                  std::error_code& error) override
    {
        error.clear();
        const bool root = id.empty();
        const auto parent = root ? std::wstring(WPD_DEVICE_OBJECT_ID) : to_wide(id);
        ComPtr<IPortableDeviceKeyCollection> keys;
        ComPtr<IEnumPortableDeviceObjectIDs> list;
        auto result = wanted_properties(keys);
        if (SUCCEEDED(result))
            result = ask([&] { return content_->EnumObjects(0, parent.c_str(), nullptr, list.ReleaseAndGetAddressOf()); });
        if (FAILED(result) || !list) {
            error = to_error(FAILED(result) ? result : E_UNEXPECTED);
            return;
        }

        // La fin de la liste se rend avec les derniers objets, ou après eux.
        for (bool more = true; more;) {
            std::array<LPWSTR, 32> batch{};
            ULONG count = 0;
            result = ask([&] { return list->Next(static_cast<ULONG>(batch.size()), batch.data(), &count); });
            std::array<TaskString, batch.size()> ids;
            for (std::size_t i = 0; i < batch.size(); ++i)
                ids[i].reset(batch[i]);
            if (FAILED(result)) {
                error = to_error(result);
                return;
            }
            more = result == S_OK && count > 0;
            for (std::size_t i = 0; i < std::min<std::size_t>(count, ids.size()); ++i) {
                if (!ids[i])
                    continue;
                ReadObject child;
                result = read_object(ids[i].get(), *keys.Get(), child);
                if (FAILED(result)) {
                    error = to_error(result);
                    continue;
                }
                // À la racine, il y a aussi l'appareil de prise de vue, les
                // contacts… : seules les mémoires m'intéressent.
                if (root && !child.storage)
                    continue;
                if (!on_object(std::move(child.object)))
                    return;
            }
        }
    }

    std::optional<DeviceObject> describe(std::string_view id, std::error_code& error) override
    {
        error.clear();
        ComPtr<IPortableDeviceKeyCollection> keys;
        ReadObject read;
        auto result = wanted_properties(keys);
        if (SUCCEEDED(result))
            result = read_object(to_wide(id).c_str(), *keys.Get(), read);
        if (FAILED(result)) {
            error = to_error(result);
            return std::nullopt;
        }
        return std::move(read.object);
    }

    std::unique_ptr<SourceFile> open(std::string_view id) override;

    std::error_code remove(std::string_view id) override
    {
        ComPtr<IPortableDevicePropVariantCollection> ids;
        ComPtr<IPortableDevicePropVariantCollection> results;
        auto wide = to_wide(id);
        auto result = create(__uuidof(PortableDevicePropVariantCollection), ids);
        if (SUCCEEDED(result)) {
            // La collection copie la valeur ; la chaîne reste à moi.
            PROPVARIANT object;
            ::PropVariantInit(&object);
            object.vt = VT_LPWSTR;
            object.pwszVal = wide.data();
            result = ids->Add(&object);
        }
        if (SUCCEEDED(result))
            result = ask([&] {
                return content_->Delete(PORTABLE_DEVICE_DELETE_NO_RECURSION, ids.Get(),
                                        results.ReleaseAndGetAddressOf());
            });
        if (FAILED(result))
            return to_deletion_error(result);

        // Un refus de l'appareil se lit dans le détail, l'appel ayant réussi.
        Variant detail;
        if (results && SUCCEEDED(results->GetAt(0, &detail.value)) && detail.value.vt == VT_ERROR
            && FAILED(detail.value.scode))
            return to_deletion_error(detail.value.scode);
        return result == S_OK ? std::error_code() : std::make_error_code(std::errc::io_error);
    }

private:
    class WpdFile;

    // Une question à la fois : un appareil USB n'y répond pas autrement. Occupé
    // par un autre programme (l'Explorateur), il demande qu'on repasse.
    template <typename Call>
    HRESULT ask(Call call)
    {
        constexpr int tries = 10;
        for (int i = 1;; ++i) {
            {
                const std::lock_guard lock(mutex_);
                const HRESULT result = call();
                if (result != win32(ERROR_BUSY) || i == tries)
                    return result;
            }
            ::Sleep(200);
        }
    }

    static HRESULT wanted_properties(ComPtr<IPortableDeviceKeyCollection>& keys)
    {
        auto result = create(__uuidof(PortableDeviceKeyCollection), keys);
        for (const auto* key :
             {&WPD_OBJECT_ORIGINAL_FILE_NAME, &WPD_OBJECT_NAME, &WPD_OBJECT_CONTENT_TYPE, &WPD_OBJECT_SIZE,
              &WPD_OBJECT_DATE_MODIFIED, &WPD_OBJECT_DATE_CREATED, &WPD_OBJECT_DATE_AUTHORED, &WPD_OBJECT_ISHIDDEN,
              &WPD_OBJECT_ISSYSTEM, &WPD_FUNCTIONAL_OBJECT_CATEGORY}) {
            if (SUCCEEDED(result))
                result = keys->Add(*key);
        }
        return result;
    }

    // Une propriété absente se lit comme telle, sans que l'ensemble échoue.
    HRESULT read_object(LPCWSTR id, IPortableDeviceKeyCollection& keys, ReadObject& read)
    {
        ComPtr<IPortableDeviceValues> values;
        const auto result = ask([&] { return properties_->GetValues(id, &keys, values.ReleaseAndGetAddressOf()); });
        if (FAILED(result))
            return result;
        if (!values)
            return E_UNEXPECTED;

        auto& object = read.object;
        object.id = to_utf8(id);
        object.name = text_of(*values.Get(), WPD_OBJECT_ORIGINAL_FILE_NAME);
        if (object.name.empty())
            object.name = text_of(*values.Get(), WPD_OBJECT_NAME);
        const auto type = guid_of(*values.Get(), WPD_OBJECT_CONTENT_TYPE);
        object.folder = type == WPD_CONTENT_TYPE_FOLDER || type == WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT;
        read.storage = type == WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT
                       && guid_of(*values.Get(), WPD_FUNCTIONAL_OBJECT_CATEGORY) == WPD_FUNCTIONAL_CATEGORY_STORAGE;
        object.hidden = flag_of(*values.Get(), WPD_OBJECT_ISHIDDEN) || flag_of(*values.Get(), WPD_OBJECT_ISSYSTEM);
        ULONGLONG size = 0;
        if (SUCCEEDED(values->GetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, &size)))
            object.size = size;
        for (const auto* key : {&WPD_OBJECT_DATE_MODIFIED, &WPD_OBJECT_DATE_CREATED, &WPD_OBJECT_DATE_AUTHORED}) {
            if (const auto date = date_of(*values.Get(), *key)) {
                object.modified = *date;
                break;
            }
        }
        return S_OK;
    }

    // Libéré le dernier, après les objets COM qui suivent.
    ComRuntime com_;
    std::mutex mutex_;
    ComPtr<IPortableDevice> device_;
    ComPtr<IPortableDeviceContent> content_;
    ComPtr<IPortableDeviceProperties> properties_;
    ComPtr<IPortableDeviceResources> resources_;
};

class WpdSession::WpdFile final : public SourceFile {
public:
    WpdFile(std::shared_ptr<WpdSession> session, std::string_view id) : session_(std::move(session)), id_(to_wide(id))
    {
    }

    std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
    {
        error.clear();
        if (buffer.empty())
            return 0;
        auto result = stream_ ? S_OK : reopen();
        if (SUCCEEDED(result) && offset != position_)
            result = go_to(offset);
        std::size_t count = 0;
        // Avant offset, le fichier est fini : rien à lire, sans que ce soit une
        // erreur.
        if (SUCCEEDED(result) && offset == position_)
            result = read_here(buffer, count);
        if (SUCCEEDED(result))
            return count;
        stream_.Reset();
        error = to_error(result);
        return 0;
    }

private:
    HRESULT reopen()
    {
        DWORD best = 0;
        position_ = 0;
        const auto result = session_->ask([&] {
            return session_->resources_->GetStream(id_.c_str(), WPD_RESOURCE_DEFAULT, STGM_READ, &best,
                                                   stream_.ReleaseAndGetAddressOf());
        });
        // La taille de lecture que préfère l'appareil.
        chunk_ = best != 0 ? best : ULONG{256} * 1024;
        return SUCCEEDED(result) && !stream_ ? E_UNEXPECTED : result;
    }

    HRESULT go_to(std::uint64_t offset)
    {
        if (seekable_) {
            LARGE_INTEGER target{};
            target.QuadPart = static_cast<LONGLONG>(offset);
            ULARGE_INTEGER reached{};
            const auto result = session_->ask([&] { return stream_->Seek(target, STREAM_SEEK_SET, &reached); });
            if (SUCCEEDED(result) && reached.QuadPart == offset) {
                position_ = offset;
                return S_OK;
            }
            // Cet appareil ne lit que d'un bout à l'autre, et je ne sais plus
            // où j'en suis.
            seekable_ = false;
            if (const auto reopened = reopen(); FAILED(reopened))
                return reopened;
        }
        if (offset < position_) {
            if (const auto reopened = reopen(); FAILED(reopened))
                return reopened;
        }
        std::vector<std::byte> skipped(static_cast<std::size_t>(std::min<std::uint64_t>(offset - position_, chunk_)));
        while (position_ < offset) {
            const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(offset - position_, skipped.size()));
            std::size_t count = 0;
            const auto result = read_here(std::span(skipped.data(), wanted), count);
            if (FAILED(result))
                return result;
            if (count < wanted)
                break; // la fin
        }
        return S_OK;
    }

    // Remplit le tampon, sauf si la fin du fichier arrive avant.
    HRESULT read_here(std::span<std::byte> buffer, std::size_t& count)
    {
        count = 0;
        while (count < buffer.size()) {
            const auto wanted = static_cast<ULONG>(std::min<std::size_t>(buffer.size() - count, chunk_));
            ULONG got = 0;
            const auto result = session_->ask([&] { return stream_->Read(buffer.data() + count, wanted, &got); });
            if (FAILED(result))
                return result;
            if (got == 0)
                break;
            count += got;
            position_ += got;
        }
        return S_OK;
    }

    std::shared_ptr<WpdSession> session_;
    std::wstring id_;
    ComPtr<IStream> stream_;
    std::uint64_t position_ = 0;
    ULONG chunk_ = 0;
    bool seekable_ = true;
};

std::unique_ptr<SourceFile> WpdSession::open(std::string_view id)
{
    return std::make_unique<WpdFile>(shared_from_this(), id);
}

} // namespace

ComRuntime::ComRuntime()
{
    // Depuis un fil à part : d'après sa documentation, l'appel place celui qui
    // le fait dans le modèle libre, et la corbeille ne pourrait plus y choisir
    // le sien.
    std::thread([this] {
        CO_MTA_USAGE_COOKIE cookie = nullptr;
        if (SUCCEEDED(::CoIncrementMTAUsage(&cookie)))
            cookie_ = cookie;
    }).join();
}

ComRuntime::~ComRuntime()
{
    if (cookie_ != nullptr)
        ::CoDecrementMTAUsage(static_cast<CO_MTA_USAGE_COOKIE>(cookie_));
}

std::shared_ptr<DeviceSession> make_wpd_session(IPortableDevice& device)
{
    auto session = std::make_shared<WpdSession>();
    return session->open_content(device) ? session : nullptr;
}

std::string to_utf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    const auto length = static_cast<int>(text.size());
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(std::max(size, 0)), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring to_wide(std::string_view text)
{
    if (text.empty())
        return {};
    const auto length = static_cast<int>(text.size());
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    std::wstring result(static_cast<std::size_t>(std::max(size, 0)), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, result.data(), size);
    return result;
}

} // namespace transfertphoto
