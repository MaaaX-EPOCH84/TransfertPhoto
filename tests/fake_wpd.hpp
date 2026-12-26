#pragma once

// Un IPortableDevice simulé : les interfaces COM de WPD sur des objets en
// mémoire, pour éprouver wpd_session.cpp sans appareil. Les collections de
// valeurs, elles, sont celles de Windows. À n'inclure que par un fichier qui
// définit INITGUID.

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

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace test_support {

struct WpdObject {
    std::wstring id;
    std::wstring parent;
    std::wstring file_name; // vide : la propriété manque
    std::wstring name;
    GUID type = WPD_CONTENT_TYPE_IMAGE;
    GUID category{};
    std::string content;
    bool sized = true;
    bool hidden = false;
    std::optional<double> modified;
    std::optional<double> created;
    HRESULT failure = S_OK; // à la lecture de ses propriétés
};

struct WpdState {
    std::vector<WpdObject> objects;
    HRESULT down = S_OK; // rendu par tout, une fois débranché
    bool seekable = true;
    DWORD best_size = 0;
    ULONG most_per_read = 1'000'000; // un appareil peut en rendre moins que demandé
    int busy = 0;                    // refus « occupé » encore à rendre
    HRESULT deletion = S_OK;         // réponse de l'appel
    HRESULT deletion_detail = S_OK;  // réponse pour l'objet
    std::atomic<int> streams = 0;
    std::atomic<int> alive = 0; // objets COM pas encore libérés
    std::atomic<int> inside = 0;
    std::atomic<bool> overlapped = false;

    WpdObject* find(LPCWSTR id)
    {
        const auto found = std::ranges::find(objects, id, &WpdObject::id);
        return found == objects.end() ? nullptr : &*found;
    }
};

// Un appel de l'application : jamais deux à la fois.
class WpdCall {
public:
    explicit WpdCall(WpdState& state) : state_(state)
    {
        if (state_.inside++ > 0)
            state_.overlapped = true;
        std::this_thread::yield();
    }
    ~WpdCall() { --state_.inside; }
    WpdCall(const WpdCall&) = delete;
    WpdCall& operator=(const WpdCall&) = delete;

    [[nodiscard]] HRESULT answer() const
    {
        if (state_.busy > 0) {
            --state_.busy;
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        return state_.down;
    }

private:
    WpdState& state_;
};

template <typename Interface>
class ComObject : public Interface {
public:
    explicit ComObject(WpdState& state) : state_(state) { ++state_.alive; }
    ComObject(const ComObject&) = delete;
    ComObject& operator=(const ComObject&) = delete;
    virtual ~ComObject() { --state_.alive; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID wanted, void** object) override
    {
        if (wanted != __uuidof(IUnknown) && wanted != __uuidof(Interface)) {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        *object = static_cast<Interface*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto left = --references_;
        if (left == 0)
            delete this;
        return left;
    }

protected:
    WpdState& state_;

private:
    std::atomic<ULONG> references_ = 1;
};

inline LPWSTR task_copy(const std::wstring& text)
{
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    auto* copy = static_cast<LPWSTR>(::CoTaskMemAlloc(bytes));
    std::memcpy(copy, text.c_str(), bytes);
    return copy;
}

class FakeWpdStream final : public ComObject<IStream> {
public:
    FakeWpdStream(WpdState& state, std::string content) : ComObject(state), content_(std::move(content)) {}

    HRESULT STDMETHODCALLTYPE Read(void* buffer, ULONG wanted, ULONG* got) override
    {
        const WpdCall call(state_);
        *got = 0;
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        const auto left = position_ < content_.size() ? content_.size() - static_cast<std::size_t>(position_) : 0;
        const auto count = std::min({left, static_cast<std::size_t>(wanted), std::size_t{state_.most_per_read}});
        std::memcpy(buffer, content_.data() + (left != 0 ? position_ : 0), count);
        position_ += count;
        *got = static_cast<ULONG>(count);
        return count < wanted ? S_FALSE : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* reached) override
    {
        const WpdCall call(state_);
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        if (!state_.seekable) {
            position_ = 3; // et la position n'est plus ce qu'elle était
            return E_NOTIMPL;
        }
        if (origin != STREAM_SEEK_SET)
            return E_INVALIDARG;
        position_ = static_cast<ULONGLONG>(move.QuadPart);
        reached->QuadPart = position_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG*, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }

private:
    std::string content_;
    ULONGLONG position_ = 0;
};

class FakeWpdResources final : public ComObject<IPortableDeviceResources> {
public:
    using ComObject::ComObject;

    HRESULT STDMETHODCALLTYPE GetStream(LPCWSTR id, REFPROPERTYKEY key, const DWORD mode, DWORD* best,
                                        IStream** stream) override
    {
        const WpdCall call(state_);
        *stream = nullptr;
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        if (key.fmtid != WPD_RESOURCE_DEFAULT.fmtid || key.pid != WPD_RESOURCE_DEFAULT.pid || mode != STGM_READ)
            return E_INVALIDARG;
        const auto* object = state_.find(id);
        if (object == nullptr)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        ++state_.streams;
        *best = state_.best_size;
        *stream = new FakeWpdStream(state_, object->content);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSupportedResources(LPCWSTR, IPortableDeviceKeyCollection**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetResourceAttributes(LPCWSTR, REFPROPERTYKEY, IPortableDeviceValues**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Delete(LPCWSTR, IPortableDeviceKeyCollection*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Cancel() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateResource(IPortableDeviceValues*, IStream**, DWORD*, LPWSTR*) override
    {
        return E_NOTIMPL;
    }
};

class FakeWpdProperties final : public ComObject<IPortableDeviceProperties> {
public:
    using ComObject::ComObject;

    HRESULT STDMETHODCALLTYPE GetValues(LPCWSTR id, IPortableDeviceKeyCollection* keys,
                                        IPortableDeviceValues** values) override
    {
        const WpdCall call(state_);
        *values = nullptr;
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        const auto* object = state_.find(id);
        if (object == nullptr)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (FAILED(object->failure))
            return object->failure;
        DWORD count = 0;
        if (keys == nullptr || FAILED(keys->GetCount(&count)) || count == 0)
            return E_INVALIDARG;

        Microsoft::WRL::ComPtr<IPortableDeviceValues> told;
        const auto created = ::CoCreateInstance(__uuidof(PortableDeviceValues), nullptr, CLSCTX_INPROC_SERVER,
                                                IID_PPV_ARGS(told.GetAddressOf()));
        if (FAILED(created))
            return created;
        const auto text = [&](REFPROPERTYKEY key, const std::wstring& value) {
            // Une propriété absente se rend comme une erreur à sa place.
            if (value.empty())
                told->SetErrorValue(key, HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            else
                told->SetStringValue(key, value.c_str());
        };
        const auto date = [&](REFPROPERTYKEY key, std::optional<double> value) {
            if (!value)
                return;
            PROPVARIANT variant;
            ::PropVariantInit(&variant);
            variant.vt = VT_DATE;
            variant.date = *value;
            told->SetValue(key, &variant);
        };
        text(WPD_OBJECT_ORIGINAL_FILE_NAME, object->file_name);
        text(WPD_OBJECT_NAME, object->name);
        told->SetGuidValue(WPD_OBJECT_CONTENT_TYPE, object->type);
        if (object->category != GUID{})
            told->SetGuidValue(WPD_FUNCTIONAL_OBJECT_CATEGORY, object->category);
        if (object->sized)
            told->SetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, object->content.size());
        if (object->hidden)
            told->SetBoolValue(WPD_OBJECT_ISHIDDEN, TRUE);
        date(WPD_OBJECT_DATE_MODIFIED, object->modified);
        date(WPD_OBJECT_DATE_CREATED, object->created);
        *values = told.Detach();
        return S_FALSE; // comme quand une des propriétés manque
    }
    HRESULT STDMETHODCALLTYPE GetSupportedProperties(LPCWSTR, IPortableDeviceKeyCollection**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyAttributes(LPCWSTR, REFPROPERTYKEY, IPortableDeviceValues**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetValues(LPCWSTR, IPortableDeviceValues*, IPortableDeviceValues**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Delete(LPCWSTR, IPortableDeviceKeyCollection*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Cancel() override { return E_NOTIMPL; }
};

class FakeWpdList final : public ComObject<IEnumPortableDeviceObjectIDs> {
public:
    FakeWpdList(WpdState& state, std::vector<std::wstring> ids) : ComObject(state), ids_(std::move(ids)) {}

    HRESULT STDMETHODCALLTYPE Next(ULONG wanted, LPWSTR* ids, ULONG* fetched) override
    {
        const WpdCall call(state_);
        *fetched = 0;
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        while (*fetched < wanted && next_ < ids_.size())
            ids[(*fetched)++] = task_copy(ids_[next_++]);
        return *fetched == wanted ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Reset() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumPortableDeviceObjectIDs**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Cancel() override { return E_NOTIMPL; }

private:
    std::vector<std::wstring> ids_;
    std::size_t next_ = 0;
};

class FakeWpdContent final : public ComObject<IPortableDeviceContent> {
public:
    using ComObject::ComObject;

    HRESULT STDMETHODCALLTYPE EnumObjects(const DWORD, LPCWSTR parent, IPortableDeviceValues*,
                                          IEnumPortableDeviceObjectIDs** list) override
    {
        const WpdCall call(state_);
        *list = nullptr;
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        std::vector<std::wstring> ids;
        for (const auto& object : state_.objects)
            if (object.parent == parent)
                ids.push_back(object.id);
        *list = new FakeWpdList(state_, std::move(ids));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Properties(IPortableDeviceProperties** properties) override
    {
        *properties = new FakeWpdProperties(state_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Transfer(IPortableDeviceResources** resources) override
    {
        *resources = new FakeWpdResources(state_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Delete(const DWORD options, IPortableDevicePropVariantCollection* ids,
                                     IPortableDevicePropVariantCollection** results) override
    {
        const WpdCall call(state_);
        if (const auto answer = call.answer(); FAILED(answer))
            return answer;
        if (options != PORTABLE_DEVICE_DELETE_NO_RECURSION)
            return E_INVALIDARG;
        // S_FALSE seul : l'objet n'est pas parti, et rien ne dit pourquoi.
        *results = nullptr;
        if (state_.deletion != S_OK)
            return state_.deletion;

        DWORD count = 0;
        PROPVARIANT id;
        ::PropVariantInit(&id);
        if (FAILED(ids->GetCount(&count)) || count != 1 || FAILED(ids->GetAt(0, &id)) || id.vt != VT_LPWSTR)
            return E_INVALIDARG;
        auto detail = state_.deletion_detail;
        if (SUCCEEDED(detail) && std::erase_if(state_.objects, [&](const auto& o) { return o.id == id.pwszVal; }) == 0)
            detail = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        ::PropVariantClear(&id);

        const auto created = ::CoCreateInstance(__uuidof(PortableDevicePropVariantCollection), nullptr,
                                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(results));
        if (FAILED(created))
            return created;
        PROPVARIANT value;
        ::PropVariantInit(&value);
        value.vt = VT_ERROR;
        value.scode = detail;
        (*results)->Add(&value);
        return FAILED(detail) ? S_FALSE : S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateObjectWithPropertiesOnly(IPortableDeviceValues*, LPWSTR*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CreateObjectWithPropertiesAndData(IPortableDeviceValues*, IStream**, DWORD*,
                                                                LPWSTR*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetObjectIDsFromPersistentUniqueIDs(IPortableDevicePropVariantCollection*,
                                                                  IPortableDevicePropVariantCollection**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Cancel() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Move(IPortableDevicePropVariantCollection*, LPCWSTR,
                                   IPortableDevicePropVariantCollection**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Copy(IPortableDevicePropVariantCollection*, LPCWSTR,
                                   IPortableDevicePropVariantCollection**) override
    {
        return E_NOTIMPL;
    }
};

class FakeWpdDevice final : public ComObject<IPortableDevice> {
public:
    using ComObject::ComObject;

    HRESULT STDMETHODCALLTYPE Content(IPortableDeviceContent** content) override
    {
        *content = nullptr;
        if (FAILED(state_.down))
            return state_.down;
        *content = new FakeWpdContent(state_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Open(LPCWSTR, IPortableDeviceValues*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SendCommand(const DWORD, IPortableDeviceValues*, IPortableDeviceValues**) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Capabilities(IPortableDeviceCapabilities**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Cancel() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Advise(const DWORD, IPortableDeviceEventCallback*, IPortableDeviceValues*,
                                     LPWSTR*) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Unadvise(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPnPDeviceID(LPWSTR*) override { return E_NOTIMPL; }
};

} // namespace test_support
