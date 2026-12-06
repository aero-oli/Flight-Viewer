#include "dataflash.h"
#include "properties.h"

#include <windows.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>

HRESULT make_flight_thumbnail(IStream* stream, UINT size, HBITMAP* image);

namespace {
using Microsoft::WRL::ComPtr;
using namespace flight;

std::atomic<long> objects{};
HINSTANCE module;
constexpr wchar_t clsid_string[] = L"{73216855-97FB-49D2-A6B6-BE683220BB27}";
constexpr wchar_t handler_key[] = LR"(SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.bin)";
constexpr wchar_t class_key[] = LR"(SOFTWARE\Classes\CLSID\{73216855-97FB-49D2-A6B6-BE683220BB27}\InProcServer32)";
constexpr wchar_t association[] = LR"(SOFTWARE\Classes\SystemFileAssociations\.bin)";
constexpr wchar_t thumbnail_id[] = L"{79CA5045-897B-4F0B-AF9F-832596ACAB33}";
constexpr wchar_t thumbnail_class_key[] = LR"(SOFTWARE\Classes\CLSID\{79CA5045-897B-4F0B-AF9F-832596ACAB33}\InProcServer32)";
constexpr wchar_t thumbnail_slot[] = LR"(SOFTWARE\Classes\.bin\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96})";
constexpr wchar_t thumbnail_interface[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t property_list[] =
    L"prop:System.ItemTypeText;System.Size;System.DateModified;"
    L"FlightViewer.FlightDate;FlightViewer.StartTime;FlightViewer.Vehicle;FlightViewer.Firmware;FlightViewer.Hardware;"
    L"FlightViewer.SystemId;FlightViewer.BoardSerial;"
    L"FlightViewer.LogDuration;FlightViewer.ArmedDuration;FlightViewer.AirborneDuration;FlightViewer.Flights;"
    L"FlightViewer.Distance;FlightViewer.MaxAltitude;FlightViewer.MaxGroundSpeed;FlightViewer.BatteryCapacity";

HRESULT properties_for(IStream* stream, IPropertyStore& store) {
    STATSTG stat{};
    const bool have_size = SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME));
    const auto size = have_size ? std::min<ULONGLONG>(stat.cbSize.QuadPart, probe_bytes) : probe_bytes;
    if (!size) return S_OK;
    std::vector<uint8_t> prefix(static_cast<size_t>(size));
    ULONG read = 0;
    const auto read_status = stream->Read(prefix.data(), static_cast<ULONG>(size), &read);
    if (FAILED(read_status)) return read_status;
    if (read > size) return STG_E_READFAULT;
    const bool whole_file = have_size && read == stat.cbSize.QuadPart;
    const auto log = inspect(std::span(prefix).first(read), whole_file);
    if (!log.recognized) return S_OK;

    const auto put = [&](Property id, PROPVARIANT& value, HRESULT status) {
        if (SUCCEEDED(status)) status = store.SetValue(key(id), value);
        PropVariantClear(&value);
        return status;
    };
    const auto str = [&](Property id, const std::string& text) {
        if (text.empty()) return S_OK;
        const std::wstring wide(text.begin(), text.end());
        PROPVARIANT value{};
        return put(id, value, InitPropVariantFromString(wide.c_str(), &value));
    };
    const auto number = [&](Property id, const std::optional<double>& field, bool duration = false) {
        if (!field) return S_OK;
        PROPVARIANT value{};
        const auto status = duration
            ? InitPropVariantFromUInt64(static_cast<ULONGLONG>(std::llround(*field * 10000000)), &value)
            : InitPropVariantFromDouble(std::round(*field * 10) / 10, &value);
        return put(id, value, status);
    };

    if (log.start_utc) {
        constexpr uint64_t filetime_epoch = 11644473600;
        const uint64_t ticks = (filetime_epoch + log.start_utc->time_since_epoch().count()) * 10000000;
        const FILETIME time{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
        for (const auto id : {Property::date, Property::start}) {
            PROPVARIANT value{};
            const auto status = put(id, value, InitPropVariantFromFileTime(&time, &value));
            if (FAILED(status)) return status;
        }
    }
    for (const auto status : {str(Property::vehicle, log.vehicle), str(Property::firmware, log.firmware),
         str(Property::hardware, log.hardware)}) {
        if (FAILED(status)) return status;
    }
    if (log.system_id) {
        PROPVARIANT value{};
        const auto hr = put(Property::system_id, value, InitPropVariantFromUInt32(*log.system_id, &value));
        if (FAILED(hr)) return hr;
    }
    if (log.board_serial) {
        PROPVARIANT value{};
        const auto hr = put(Property::board_serial, value, InitPropVariantFromInt32(*log.board_serial, &value));
        if (FAILED(hr)) return hr;
    }
    if (log.damaged) return S_OK;
    for (const auto status : {number(Property::duration, log.duration, true),
         number(Property::armed, log.armed, true), number(Property::airborne, log.airborne, true),
         number(Property::distance, log.distance), number(Property::altitude, log.altitude),
         number(Property::speed, log.max_speed), number(Property::battery, log.battery[0])}) {
        if (FAILED(status)) return status;
    }
    if (log.flight_count) {
        PROPVARIANT value{};
        return put(Property::flights, value, InitPropVariantFromUInt32(*log.flight_count, &value));
    }
    return S_OK;
}

class Handler final : public IInitializeWithStream, public IPropertyStore, public IPropertyStoreCapabilities,
                      public IThumbnailProvider {
    std::atomic<ULONG> refs{1};
    const bool thumbnail;
    ComPtr<IPropertyStore> store;
    ComPtr<IStream> stream;
public:
    explicit Handler(bool thumbnail_mode) : thumbnail(thumbnail_mode) { ++objects; }
    ~Handler() { stream.Reset(); store.Reset(); --objects; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IInitializeWithStream)) *out = static_cast<IInitializeWithStream*>(this);
        else if (thumbnail && iid == __uuidof(IThumbnailProvider)) *out = static_cast<IThumbnailProvider*>(this);
        else if (!thumbnail && iid == __uuidof(IPropertyStore)) *out = static_cast<IPropertyStore*>(this);
        else if (!thumbnail && iid == __uuidof(IPropertyStoreCapabilities)) *out = static_cast<IPropertyStoreCapabilities*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining = --refs;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE Initialize(IStream* input, DWORD mode) override {
        if (!input) return E_POINTER;
        if ((mode & 3) != STGM_READ) return STG_E_ACCESSDENIED;
        if (store || stream) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (thumbnail) {
            stream = input;
            return S_OK;
        }
        ComPtr<IPropertyStore> local;
        auto hr = PSCreateMemoryPropertyStore(IID_PPV_ARGS(&local));
        if (FAILED(hr)) return hr;
        try {
            hr = properties_for(input, *local.Get());
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
        if (SUCCEEDED(hr)) store = std::move(local);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = 0;
        return store ? store->GetCount(count) : E_UNEXPECTED;
    }
    HRESULT STDMETHODCALLTYPE GetAt(DWORD index, PROPERTYKEY* result) override {
        if (!result) return E_POINTER;
        *result = {};
        return store ? store->GetAt(index, result) : E_UNEXPECTED;
    }
    HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY prop, PROPVARIANT* value) override {
        if (!value) return E_POINTER;
        PropVariantInit(value);
        return store ? store->GetValue(prop, value) : E_UNEXPECTED;
    }
    HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit() override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE IsPropertyWritable(REFPROPERTYKEY) override { return S_FALSE; }
    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT size, HBITMAP* image, WTS_ALPHATYPE* alpha) override {
        if (!image || !alpha) return E_POINTER;
        *image = nullptr;
        *alpha = WTSAT_UNKNOWN;
        if (!stream) return E_UNEXPECTED;
        try {
            const auto hr = make_flight_thumbnail(stream.Get(), size, image);
            if (SUCCEEDED(hr)) *alpha = WTSAT_ARGB;
            return hr;
        } catch (const HRESULT hr) {
            return hr;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }
};

class Factory final : public IClassFactory {
    std::atomic<ULONG> refs{1};
    const bool thumbnail;
public:
    explicit Factory(bool thumbnail_mode) : thumbnail(thumbnail_mode) { ++objects; }
    ~Factory() { --objects; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
        *out = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining = --refs;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* handler = new (std::nothrow) Handler(thumbnail);
        if (!handler) return E_OUTOFMEMORY;
        const auto hr = handler->QueryInterface(iid, out);
        handler->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) ++objects;
        else --objects;
        return S_OK;
    }
};

LSTATUS read_value(const wchar_t* path, const wchar_t* name, std::wstring_view expected, bool& matches) {
    wchar_t value[2048]{};
    DWORD bytes = sizeof value;
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, path, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                                    nullptr, value, &bytes);
    matches = status == ERROR_SUCCESS && expected == value;
    return status;
}

LSTATUS set_value(const wchar_t* path, const wchar_t* name, const wchar_t* value) {
    HKEY key_handle;
    auto status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
                                 nullptr, &key_handle, nullptr);
    if (status != ERROR_SUCCESS) return status;
    status = RegSetValueExW(key_handle, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value),
                           static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(key_handle);
    return status;
}

LSTATUS remove_value(const wchar_t* path, const wchar_t* name, std::wstring_view expected) {
    bool matches;
    read_value(path, name, expected, matches);
    if (!matches) return ERROR_SUCCESS;
    HKEY handle;
    auto status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &handle);
    if (status != ERROR_SUCCESS) return status;
    status = RegDeleteValueW(handle, name ? name : L"");
    RegCloseKey(handle);
    return status;
}

std::wstring module_path() {
    wchar_t buffer[32768];
    const auto length = GetModuleFileNameW(module, buffer, ARRAYSIZE(buffer));
    return length && length < ARRAYSIZE(buffer) ? std::wstring(buffer, length) : L"";
}

std::wstring schema_path(const std::wstring& path) {
    return path.substr(0, path.find_last_of(L'\\') + 1) + L"FlightViewer.propdesc";
}

void clean_empty(const wchar_t* path) {
    HKEY handle;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &handle) != ERROR_SUCCESS) return;
    DWORD children = 0, values = 0;
    const auto status = RegQueryInfoKeyW(handle, nullptr, nullptr, nullptr, &children, nullptr, nullptr,
                                         &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(handle);
    if (status == ERROR_SUCCESS && !children && !values) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, path, KEY_WOW64_64KEY, 0);
}

HRESULT unregister_handler(const std::wstring& path) {
    bool owns_class;
    read_value(class_key, nullptr, path, owns_class);
    if (!owns_class) return S_OK;
    LSTATUS error = ERROR_SUCCESS;
    const auto remove = [&](const wchar_t* key_path, const wchar_t* name, std::wstring_view value) {
        if (const auto status = remove_value(key_path, name, value); status != ERROR_SUCCESS) error = status;
    };
    remove(handler_key, nullptr, clsid_string);
    remove(association, L"PreviewDetails", property_list);
    remove(association, L"FullDetails", property_list);
    bool owns_thumbnail;
    read_value(thumbnail_class_key, nullptr, path, owns_thumbnail);
    if (owns_thumbnail) {
        remove(thumbnail_slot, nullptr, thumbnail_id);
        remove(thumbnail_class_key, L"ThreadingModel", L"Apartment");
        remove(thumbnail_class_key, nullptr, path);
        clean_empty(thumbnail_slot);
        clean_empty(thumbnail_class_key);
        clean_empty(LR"(SOFTWARE\Classes\CLSID\{79CA5045-897B-4F0B-AF9F-832596ACAB33})");
    }
    const auto schema_status = PSUnregisterPropertySchema(schema_path(path).c_str());
    if (error == ERROR_SUCCESS) {
        remove(class_key, L"ThreadingModel", L"Apartment");
        remove(class_key, nullptr, path);
        clean_empty(class_key);
        clean_empty(LR"(SOFTWARE\Classes\CLSID\{73216855-97FB-49D2-A6B6-BE683220BB27})");
        clean_empty(handler_key);
        clean_empty(association);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : schema_status;
}

LSTATUS register_thumbnail(const std::wstring& path) {
    bool ours;
    const auto slot = read_value(thumbnail_slot, nullptr, thumbnail_id, ours);
    if (slot != ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    wchar_t current[128]{};
    DWORD capacity = ARRAYSIZE(current);
    const auto assoc = AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_SHELLEXTENSION, L".bin",
                                        thumbnail_interface, current, &capacity);
    if ((assoc == S_OK && current[0]) || assoc == S_FALSE) return ERROR_SUCCESS;
    if (read_value(thumbnail_class_key, nullptr, path, ours) != ERROR_FILE_NOT_FOUND && !ours) return ERROR_SUCCESS;
    auto status = set_value(thumbnail_class_key, nullptr, path.c_str());
    if (status == ERROR_SUCCESS) status = set_value(thumbnail_class_key, L"ThreadingModel", L"Apartment");
    if (status == ERROR_SUCCESS) status = set_value(thumbnail_slot, nullptr, thumbnail_id);
    return status;
}

HRESULT register_handler(const std::wstring& path) {
    bool owns_handler, owns_class;
    const auto current = read_value(handler_key, nullptr, clsid_string, owns_handler);
    const auto cls = read_value(class_key, nullptr, path, owns_class);
    if ((!owns_handler && current != ERROR_FILE_NOT_FOUND) || (!owns_class && cls != ERROR_FILE_NOT_FOUND)) {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    const auto schema = schema_path(path);
    auto status = set_value(class_key, nullptr, path.c_str());
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    auto result = PSRegisterPropertySchema(schema.c_str());
    if (result == INPLACE_S_TRUNCATED) {
        // Some Windows builds return a warning for a usable schema. Require every
        // description to resolve to its expected type before linking the handler.
        constexpr std::array<VARTYPE, 15> types{VT_FILETIME, VT_FILETIME, VT_LPWSTR, VT_LPWSTR, VT_LPWSTR,
            VT_UI8, VT_UI8, VT_UI8, VT_UI4, VT_R8, VT_R8, VT_R8, VT_R8, VT_UI4, VT_I4};
        result = S_OK;
        for (size_t i = 0; i < types.size(); ++i) {
            const auto id = static_cast<Property>(static_cast<DWORD>(Property::date) + i);
            ComPtr<IPropertyDescription> description;
            VARTYPE type = VT_EMPTY;
            if (FAILED(PSGetPropertyDescription(key(id), IID_PPV_ARGS(&description))) ||
                FAILED(description->GetPropertyType(&type)) || type != types[i]) {
                result = E_FAIL;
                break;
            }
        }
    }
    if (result == S_OK) {
        status = set_value(class_key, L"ThreadingModel", L"Apartment");
        for (const auto name : {L"PreviewDetails", L"FullDetails"}) {
            if (status != ERROR_SUCCESS) break;
            bool matches;
            if (read_value(association, name, property_list, matches) == ERROR_FILE_NOT_FOUND) {
                status = set_value(association, name, property_list);
            }
        }
        if (status == ERROR_SUCCESS) status = set_value(handler_key, nullptr, clsid_string);
        if (status == ERROR_SUCCESS) status = register_thumbnail(path);
        result = HRESULT_FROM_WIN32(status);
    }
    if (result != S_OK) {
        unregister_handler(path);
        return FAILED(result) ? result : E_FAIL;
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) module = instance;
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (clsid != flight::handler_clsid && clsid != flight::thumbnail_clsid) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) Factory(clsid == flight::thumbnail_clsid);
    if (!factory) return E_OUTOFMEMORY;
    const auto hr = factory->QueryInterface(iid, out);
    factory->Release();
    return hr;
}
STDAPI DllCanUnloadNow() { return objects == 0 ? S_OK : S_FALSE; }
STDAPI DllRegisterServer() {
    try {
        const auto path = module_path();
        return path.empty() ? E_FAIL : register_handler(path);
    } catch (...) { return E_FAIL; }
}
STDAPI DllUnregisterServer() {
    try {
        const auto path = module_path();
        return path.empty() ? E_FAIL : unregister_handler(path);
    } catch (...) { return E_FAIL; }
}
