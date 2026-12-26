#include <winsock2.h>
#include <ws2ipdef.h>
#include <iptypes.h>
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/silent_privacy.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <dwmapi.h>
#include <wlanapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <uiautomation.h>
#include <wbemidl.h>
#include <iphlpapi.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Media.Audio.h>
#include <winrt/Windows.Media.Devices.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>

namespace lume::platform::windows::control_center {
namespace {
using winrt::com_ptr;
namespace Radios = winrt::Windows::Devices::Radios;
namespace Operators = winrt::Windows::Networking::NetworkOperators;
namespace Connectivity = winrt::Windows::Networking::Connectivity;

// --- radios ---------------------------------------------------------------
std::vector<Radios::Radio> AllRadios() {
    std::vector<Radios::Radio> out;
    try { for (auto radio : Radios::Radio::GetRadiosAsync().get()) out.push_back(radio); } catch (...) { diag::Log("control-center", "caught: radio enumeration"); }
    return out;
}
bool Wireless(Radios::RadioKind kind) {
    return kind == Radios::RadioKind::WiFi || kind == Radios::RadioKind::Bluetooth || kind == Radios::RadioKind::MobileBroadband;
}
bool SetState(Radios::Radio& radio, bool on) {
    try {
        return radio.SetStateAsync(on ? Radios::RadioState::On : Radios::RadioState::Off).get() == Radios::RadioAccessStatus::Allowed;
    } catch (...) { return false; }
}
// Radios turned off by Lume's airplane mode, restored when it is switched off.
std::set<std::wstring> airplaneRestore;

// --- Wi-Fi network ----------------------------------------------------------
void ReadWifi(State& state) {
    if (!HasExistingCapabilityAccess(L"wiFiControl")) return;
    HANDLE handle = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) return;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems && state.ssid.empty(); ++i) {
            if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attributes = nullptr;
            if (WlanQueryInterface(handle, &list->InterfaceInfo[i].InterfaceGuid, wlan_intf_opcode_current_connection, nullptr,
                                   &size, reinterpret_cast<void**>(&attributes), nullptr) != ERROR_SUCCESS || !attributes) continue;
            const auto& ssid = attributes->wlanAssociationAttributes.dot11Ssid;
            const std::string bytes(reinterpret_cast<const char*>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
            const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
            std::wstring name(static_cast<std::size_t>(std::max(length, 0)), L'\0');
            if (length > 0) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), name.data(), length);
            state.ssid = name;
            state.signal = static_cast<int>(attributes->wlanAssociationAttributes.wlanSignalQuality);
            WlanFreeMemory(attributes);
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(handle, nullptr);
}
void ReadAdapters(State& state) {
    ULONG bytes = 16 * 1024;
    std::vector<unsigned char> buffer(bytes);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                                 nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &bytes);
        if (result == ERROR_BUFFER_OVERFLOW) { buffer.resize(bytes); continue; }
        if (result != NO_ERROR) return;
        state.wifiAdapter=false;
        for (auto* adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter; adapter = adapter->Next) {
            if(adapter->IfType==IF_TYPE_IEEE80211) state.wifiAdapter=true;
            if (adapter->OperStatus == IfOperStatusUp && adapter->IfType == IF_TYPE_ETHERNET_CSMACD && adapter->FirstUnicastAddress)
                state.ethernet=true;
        }
        return;
    }
}

// --- mobile hotspot -------------------------------------------------------
std::optional<Operators::NetworkOperatorTetheringManager> Tethering(std::wstring& reason) {
    try {
        const auto profile = Connectivity::NetworkInformation::GetInternetConnectionProfile();
        if (!profile) { reason = L"no-network"; return std::nullopt; }
        const auto capability = Operators::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile);
        if (capability != Operators::TetheringCapability::Enabled) {
            reason = capability == Operators::TetheringCapability::DisabledByGroupPolicy ? L"policy" :
                     capability == Operators::TetheringCapability::DisabledByHardwareLimitation ? L"hardware" : L"unsupported";
            return std::nullopt;
        }
        return Operators::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
    } catch (...) { reason = L"unsupported"; return std::nullopt; }
}

// --- audio ------------------------------------------------------------------
// Undocumented but stable since Windows 7; the only way to change the
// default output device. Used only for SetDefaultEndpoint.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
constexpr CLSID PolicyConfigClient{0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
com_ptr<IMMDeviceEnumerator> Devices() {
    com_ptr<IMMDeviceEnumerator> devices;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put()));
    return devices;
}
com_ptr<IAudioEndpointVolume> Endpoint() {
    com_ptr<IAudioEndpointVolume> endpoint;
    com_ptr<IMMDevice> device;
    if (const auto devices = Devices(); devices && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put())))
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, endpoint.put_void());
    return endpoint;
}
std::wstring DeviceId(IMMDevice* device) {
    LPWSTR id = nullptr;
    std::wstring out;
    if (SUCCEEDED(device->GetId(&id)) && id) out = id;
    CoTaskMemFree(id);
    return out;
}
void ReadAudio(State& state) {
    const auto devices = Devices();
    if (!devices) return;
    com_ptr<IMMDevice> current;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, current.put()))) state.output = DeviceId(current.get());
    com_ptr<IMMDeviceCollection> all;
    UINT count = 0;
    if (SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, all.put())) && SUCCEEDED(all->GetCount(&count)))
        for (UINT i = 0; i < count && i < 32; ++i) {
            com_ptr<IMMDevice> device;
            com_ptr<IPropertyStore> properties;
            if (FAILED(all->Item(i, device.put())) || FAILED(device->OpenPropertyStore(STGM_READ, properties.put()))) continue;
            PROPVARIANT name;
            PropVariantInit(&name);
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
                state.outputs.push_back({DeviceId(device.get()), name.pwszVal});
            PropVariantClear(&name);
        }
    if (const auto endpoint = Endpoint()) {
        float level = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(endpoint->GetMute(&muted))) {
            state.audioAvailable = true;
            state.volume = static_cast<int>(std::lround(level * 100));
            state.muted = muted != FALSE;
        }
    }
}
// Cheap half of ReadAudio: default endpoint, volume and mute without opening
// every render device's property store.
void ReadAudioLevels(State& state) {
    const auto devices = Devices();
    if (!devices) { state.audioAvailable = false; return; }
    com_ptr<IMMDevice> current;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, current.put())))
        state.output = DeviceId(current.get());
    const auto endpoint = Endpoint();
    float level = 0;
    BOOL muted = FALSE;
    if (endpoint && SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(endpoint->GetMute(&muted))) {
        state.audioAvailable = true;
        state.volume = static_cast<int>(std::lround(level * 100));
        state.muted = muted != FALSE;
    } else {
        state.audioAvailable = false;
    }
}

std::wstring SpatialFormat(const std::wstring& output) {
    namespace audio = winrt::Windows::Media::Audio;
    namespace media = winrt::Windows::Media::Devices;
    using Format = audio::SpatialAudioFormatSubtype;
    try {
        const auto id = media::MediaDevice::GetDefaultAudioRenderId(media::AudioDeviceRole::Default);
        if (output.empty() || std::wstring_view(id).find(output) == std::wstring_view::npos) return {};
        const auto config = audio::SpatialAudioDeviceConfiguration::GetForDeviceId(id);
        if (!config || !config.IsSpatialAudioSupported()) return L"unsupported";
        const auto format = config.ActiveSpatialAudioFormat();
        if (format.empty() || format == L"{00000000-0000-0000-0000-000000000000}") return L"off";
        if (format == Format::WindowsSonic()) return L"Windows Sonic";
        if (format == Format::DolbyAtmosForHeadphones() || format == Format::DolbyAtmosForHomeTheater() ||
            format == Format::DolbyAtmosForSpeakers()) return L"Dolby Atmos";
        if (format == Format::DTSHeadphoneX()) return L"DTS Headphone:X";
        if (format == Format::DTSXUltra()) return L"DTS:X Ultra";
        return L"on";
    } catch (const winrt::hresult_error&) { return {}; }
}
// The sound page is polled every couple of seconds. Spatial audio settings
// only change from Windows Settings (which the panel hands off to and closes),
// so keep the WinRT lookup for a short while and revalidate per output device.
std::mutex spatialMutex;
std::wstring spatialDevice, spatialFormat;
ULONGLONG spatialAt = 0;
std::wstring CachedSpatialFormat(const std::wstring& output) {
    std::lock_guard lock(spatialMutex);
    const auto now = GetTickCount64();
    if (spatialDevice != output || now < spatialAt || now - spatialAt >= 30000) {
        spatialDevice = output;
        spatialFormat = SpatialFormat(output);
        spatialAt = now;
    }
    return spatialFormat;
}

std::wstring SessionName(IAudioSessionControl2* session) {
    wchar_t* text = nullptr;
    std::wstring name;
    if (SUCCEEDED(session->GetDisplayName(&text)) && text && *text != L'@') name = text;
    CoTaskMemFree(text);
    DWORD pid = 0;
    if (!name.empty() || FAILED(session->GetProcessId(&pid)) || !pid) return name;
    winrt::handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    wchar_t path[1024]{};
    DWORD length = ARRAYSIZE(path);
    if (process && QueryFullProcessImageNameW(process.get(), 0, path, &length)) {
        const auto file = wcsrchr(path, L'\\');
        name = file ? file + 1 : path;
        if (name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".exe")) name.resize(name.size() - 4);
    }
    return name;
}
// A session keeps its instance identifier for its lifetime. Resolving the
// executable name opens a process and reads its image path, so do that once per
// session instead of on every poll. Misses stay uncached so they can recover.
std::wstring CachedSessionName(IAudioSessionControl2* session, const std::wstring& id) {
    static std::mutex mutex;
    static std::map<std::wstring, std::wstring> names;
    {
        std::lock_guard lock(mutex);
        if (const auto found = names.find(id); found != names.end()) return found->second;
    }
    auto name = SessionName(session);
    if (!name.empty()) {
        std::lock_guard lock(mutex);
        if (names.size() >= 256) names.clear();
        names[id] = name;
    }
    return name;
}

// An app can restart or move to another endpoint while a slider is held.
// Match the live session instance, never its row index or process name.
template<class Visit> bool VisitSessions(const std::wstring& output, Visit visit) {
    const auto devices = Devices();
    com_ptr<IMMDevice> device;
    com_ptr<IAudioSessionManager2> manager;
    com_ptr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put())) ||
        (!output.empty() && output != DeviceId(device.get())) ||
        FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, manager.put_void())) ||
        FAILED(manager->GetSessionEnumerator(sessions.put())) || FAILED(sessions->GetCount(&count))) return false;
    for (int i = 0; i < count; ++i) {
        com_ptr<IAudioSessionControl> control;
        if (FAILED(sessions->GetSession(i, control.put()))) continue;
        const auto session = control.try_as<IAudioSessionControl2>();
        const auto volume = control.try_as<ISimpleAudioVolume>();
        AudioSessionState status{};
        if (!session || !volume || FAILED(session->GetState(&status)) || status == AudioSessionStateExpired) continue;
        wchar_t* raw = nullptr;
        if (FAILED(session->GetSessionInstanceIdentifier(&raw)) || !raw) continue;
        const std::wstring id(raw);
        CoTaskMemFree(raw);
        if (!id.empty() && visit(id, session.get(), volume.get())) return true;
    }
    return false;
}

// --- brightness -------------------------------------------------------------
struct DisplayInfo {
    std::wstring device, name;
    bool internal = false;
};
std::vector<DisplayInfo> ActiveDisplays() {
    std::vector<DisplayInfo> out;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return out;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) return out;
    paths.resize(pathCount);
    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        DisplayInfo info;
        info.device = source.viewGdiDeviceName;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) info.name = target.monitorFriendlyDeviceName;
        const auto tech = path.targetInfo.outputTechnology;
        info.internal = tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                        tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
        if (info.name.empty()) info.name = info.internal ? L"内置显示器" : info.device.substr(info.device.find_last_of(L'\\') + 1);
        if (std::none_of(out.begin(), out.end(), [&](const auto& d) { return d.device == info.device; })) out.push_back(info);
    }
    return out;
}
HMONITOR MonitorFor(const std::wstring& device) {
    struct Search { const std::wstring* device; HMONITOR found = nullptr; } search{&device};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) && *s.device == info.szDevice) { s.found = monitor; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
// DDC/CI over the monitor cable: external displays.
template <typename F> bool WithPhysical(const std::wstring& device, F&& use) {
    const auto monitor = MonitorFor(device);
    DWORD count = 0;
    if (!monitor || !GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count || count > 8) return false;
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, physical.data())) return false;
    const bool ok = use(physical[0].hPhysicalMonitor);
    DestroyPhysicalMonitors(count, physical.data());
    return ok;
}
std::optional<int> DdcRead(const std::wstring& device) {
    int percent = -1;
    WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) return false;
        percent = static_cast<int>(std::lround(100.0 * (current - minimum) / (maximum - minimum)));
        return true;
    });
    return percent >= 0 ? std::optional<int>(percent) : std::nullopt;
}
bool DdcWrite(const std::wstring& device, int percent) {
    return WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) return false;
        return SetMonitorBrightness(handle, minimum + static_cast<DWORD>(std::lround((maximum - minimum) * percent / 100.0))) != FALSE;
    });
}
// WMI: laptop and tablet panels.
com_ptr<IWbemServices> Wmi() {
    com_ptr<IWbemLocator> locator;
    com_ptr<IWbemServices> services;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(locator.put())))) return nullptr;
    BSTR space = SysAllocString(L"ROOT\\WMI");
    const HRESULT connected = locator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr, services.put());
    SysFreeString(space);
    if (FAILED(connected)) return nullptr;
    CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                      RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return services;
}
std::optional<int> WmiRead() {
    const auto services = Wmi();
    if (!services) return std::nullopt;
    com_ptr<IEnumWbemClassObject> rows;
    BSTR language = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    const HRESULT hr = services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put());
    SysFreeString(language);
    SysFreeString(query);
    if (FAILED(hr) || !rows) return std::nullopt;
    com_ptr<IWbemClassObject> row;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned) return std::nullopt;
    VARIANT value;
    VariantInit(&value);
    std::optional<int> out;
    if (SUCCEEDED(row->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)) && (value.vt == VT_UI1 || value.vt == VT_I4))
        out = value.vt == VT_UI1 ? value.bVal : value.lVal;
    VariantClear(&value);
    return out;
}
bool WmiWrite(int percent) {
    const auto services = Wmi();
    if (!services) return false;
    com_ptr<IEnumWbemClassObject> rows;
    BSTR language = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    const HRESULT hr = services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put());
    SysFreeString(language);
    SysFreeString(query);
    if (FAILED(hr) || !rows) return false;
    com_ptr<IWbemClassObject> row, type, signature, input;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned) return false;
    VARIANT path;
    VariantInit(&path);
    if (FAILED(row->Get(L"__PATH", 0, &path, nullptr, nullptr)) || path.vt != VT_BSTR) return false;
    BSTR className = SysAllocString(L"WmiMonitorBrightnessMethods"), method = SysAllocString(L"WmiSetBrightness");
    bool ok = SUCCEEDED(services->GetObject(className, 0, nullptr, type.put(), nullptr)) &&
              SUCCEEDED(type->GetMethod(method, 0, signature.put(), nullptr)) && SUCCEEDED(signature->SpawnInstance(0, input.put()));
    if (ok) {
        VARIANT timeout, level;
        VariantInit(&timeout);
        VariantInit(&level);
        timeout.vt = VT_I4;timeout.lVal = 0;
        level.vt = VT_UI1;level.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
        ok = SUCCEEDED(input->Put(L"Timeout", 0, &timeout, 0)) && SUCCEEDED(input->Put(L"Brightness", 0, &level, 0)) &&
             SUCCEEDED(services->ExecMethod(path.bstrVal, method, 0, nullptr, input.get(), nullptr, nullptr));
    }
    SysFreeString(className);
    SysFreeString(method);
    VariantClear(&path);
    return ok;
}
// How each adjustable display is driven; refreshed with readBrightness.
struct Adjustable { std::wstring device, name; bool wmi = false; int level = 0; };
std::vector<Adjustable> adjustable;
void ReadBrightness() {
    adjustable.clear();
    bool wmiUsed = false;
    for (const auto& display : ActiveDisplays()) {
        if (display.internal && !wmiUsed) {
            if (const auto level = WmiRead()) {
                adjustable.push_back({display.device, display.name, true, *level});
                wmiUsed = true;
                continue;
            }
        }
        if (const auto level = DdcRead(display.device)) adjustable.push_back({display.device, display.name, false, *level});
    }
}

// --- notification area -----------------------------------------------------
HWND Win10Chevron() {
    const HWND notify = FindWindowExW(FindWindowW(L"Shell_TrayWnd", nullptr), nullptr, L"TrayNotifyWnd", nullptr);
    const HWND button = notify ? FindWindowExW(notify, nullptr, L"Button", nullptr) : nullptr;
    // IsWindowVisible also tests the parent, which Lume may have hidden.
    return button && (GetWindowLongPtrW(button,GWL_STYLE)&WS_VISIBLE) ? button : nullptr;
}
// Windows 11: the chevron is the leftmost SystemTray.NormalButton and, unlike
// app icons, has no Image child. Language independent.
com_ptr<IUIAutomationInvokePattern> Win11Chevron(HWND tray) {
    // Explorer creates the overflow lazily. Its absence before the first click
    // says nothing about whether the chevron exists.
    com_ptr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(automation.put()))) &&
        FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(automation.put())))) return nullptr;
    if (const auto limits=automation.try_as<IUIAutomation2>()) {
        limits->put_ConnectionTimeout(500);
        limits->put_TransactionTimeout(700);
    }
    // Hidden taskbars expose no descendants through their root UIA provider.
    // Explorer's XAML child still exposes the chevron without revealing the bar.
    const HWND bridge=FindWindowExW(tray,nullptr,L"Windows.UI.Composition.DesktopWindowContentBridge",nullptr);
    VARIANT name;
    VariantInit(&name);
    name.vt = VT_BSTR;name.bstrVal = SysAllocString(L"SystemTray.NormalButton");
    com_ptr<IUIAutomationCondition> byClass, image;
    automation->CreatePropertyCondition(UIA_ClassNamePropertyId, name, byClass.put());
    VariantClear(&name);
    VARIANT type;
    VariantInit(&type);
    type.vt = VT_I4;type.lVal = UIA_ImageControlTypeId;
    automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, image.put());
    com_ptr<IUIAutomationCacheRequest> cache;
    if(!byClass||!image||FAILED(automation->CreateCacheRequest(cache.put()))||!cache||FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)))return nullptr;
    const auto started=GetTickCount64();
    for(HWND host : {bridge,tray}) {
        if(!host)continue;
        if(GetTickCount64()-started>=700)break;
        com_ptr<IUIAutomationElement> root;
        com_ptr<IUIAutomationElementArray> buttons;
        int count=0;
        if(FAILED(automation->ElementFromHandle(host,root.put()))||!root||GetTickCount64()-started>=700||
           FAILED(root->FindAllBuildCache(TreeScope_Descendants,byClass.get(),cache.get(),buttons.put()))||!buttons||
           FAILED(buttons->get_Length(&count)))continue;
        std::vector<std::pair<LONG,com_ptr<IUIAutomationElement>>> candidates;
        for(int i=0;i<count;++i){
            com_ptr<IUIAutomationElement> button;
            RECT bounds{};
            if(SUCCEEDED(buttons->GetElement(i,button.put()))&&button&&SUCCEEDED(button->get_CachedBoundingRectangle(&bounds))&&!IsRectEmpty(&bounds))
                candidates.emplace_back(bounds.left,std::move(button));
        }
        std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        for(const auto& [left,button]:candidates){
            if(GetTickCount64()-started>=700)break;
            com_ptr<IUIAutomationElement> child;
            if(FAILED(button->FindFirst(TreeScope_Descendants,image.get(),child.put()))||child)continue;
            com_ptr<IUIAutomationInvokePattern> invoke;
            if(SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(invoke.put())))&&invoke)return invoke;
        }
    }
    return nullptr;
}
bool VisibleTrayWindow(HWND window) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)) return false;
    DWORD cloaked=0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return false;
    if (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_LAYERED) {
        COLORREF key=0;BYTE alpha=255;DWORD flags=0;
        if (GetLayeredWindowAttributes(window,&key,&alpha,&flags) && (flags&LWA_ALPHA) && !alpha) return false;
    }
    RECT bounds{},intersection{};MONITORINFO monitor{sizeof(monitor)};
    return GetWindowRect(window,&bounds) && GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor) &&
        IntersectRect(&intersection,&bounds,&monitor.rcMonitor) &&
        intersection.right-intersection.left>8 && intersection.bottom-intersection.top>8;
}
HWND VisibleOverflow() {
    for (const auto* name : {L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"}) {
        const auto window=FindWindowW(name,nullptr);if(VisibleTrayWindow(window))return window;
    }
    return nullptr;
}

// Explorer may complete layout after Invoke, or resize the grid when icons
// change. Always measure again. Corrections must not steal focus from menus.
enum class Placement { Failed, Aligned, Moved };
Placement PlaceOverflow(HWND window, POINT anchor, bool opening) {
    RECT bounds{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetWindowRect(window, &bounds) || IsRectEmpty(&bounds) ||
        !GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return Placement::Failed;
    const auto& area = monitor.rcMonitor;
    const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const LONG x = std::clamp(anchor.x - width / 2, area.left, std::max(area.left, area.right - width));
    const LONG y = std::clamp(anchor.y - height, area.top, std::max(area.top, area.bottom - height));
    if (!opening && bounds.left == x && bounds.top == y) return Placement::Aligned;
    const UINT flags = SWP_NOSIZE | SWP_NOACTIVATE | (opening ? 0 : SWP_NOZORDER | SWP_ASYNCWINDOWPOS);
    return SetWindowPos(window, HWND_TOPMOST, x, y, 0, 0, flags) ? Placement::Moved : Placement::Failed;
}

// Out-of-context events are delivered on the worker that installed the hook.
// Record dismissal even if Explorer immediately reuses the same HWND.
struct OverflowWatch {
    HWND window;
    bool dismissed = false;
    bool layoutChanged = true;
};
thread_local OverflowWatch* currentOverflow = nullptr;
std::atomic<unsigned> overflowGeneration{0};
void CALLBACK OverflowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!currentOverflow || window != currentOverflow->window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_DESTROY) currentOverflow->dismissed = true;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) currentOverflow->layoutChanged = true;
}
}  // namespace

void InvalidateSoundDetailsCache() {
    std::lock_guard lock(spatialMutex);
    spatialDevice.clear();spatialFormat.clear();spatialAt = 0;
}

State Read(const std::wstring& display, bool readBrightness, bool allowCached) {
    // Slow fields change rarely. Re-enumerating WinRT radios, adapters,
    // tethering and every audio endpoint every 2 s kept the worker busy;
    // reuse them for quick refreshes and re-read at most every 15 s.
    static State slowState;
    static ULONGLONG slowAt = 0;
    static bool haveSlow = false;
    const auto now = GetTickCount64();
    const bool refreshSlow = !allowCached || !haveSlow || readBrightness || now - slowAt >= 15000;
    State state;
    if (refreshSlow) {
        const auto radios = AllRadios();
        for (const auto& radio : radios) {
            const bool on = radio.State() == Radios::RadioState::On;
            if (radio.Kind() == Radios::RadioKind::WiFi && !state.wifi.available) state.wifi = {true, on};
            if (radio.Kind() == Radios::RadioKind::Bluetooth && !state.bluetooth.available) state.bluetooth = {true, on};
            if (Wireless(radio.Kind())) {
                state.airplaneAvailable = true;
                if (on) state.airplaneOn = false;
            }
        }
        // Airplane is on only when every wireless radio is off.
        if (state.airplaneAvailable) {
            state.airplaneOn = true;
            for (const auto& radio : radios)
                if (Wireless(radio.Kind()) && radio.State() == Radios::RadioState::On) state.airplaneOn = false;
        }
        if (state.wifi.on) ReadWifi(state);
        ReadAdapters(state);
        if (const auto manager = Tethering(state.hotspotReason)) {
            state.hotspotAvailable = true;
            try { state.hotspotOn = manager->TetheringOperationalState() == Operators::TetheringOperationalState::On; } catch (...) { diag::Log("control-center", "caught: hotspot state read"); }
        }
        ReadAudio(state);
        if (readBrightness) ReadBrightness();
    } else {
        state = slowState;
        // Cheap values may change outside Lume: volume keys, Wi-Fi roaming.
        state.ssid.clear();
        state.signal = 0;
        if (state.wifi.on) ReadWifi(state);
        ReadAudioLevels(state);
    }
    // Campus, hotel and cafe Wi-Fi often report constrained Internet access
    // while Windows waits for the browser sign-in. Only a WLAN profile counts.
    try {
        const auto profile = Connectivity::NetworkInformation::GetInternetConnectionProfile();
        state.captivePortal = profile && profile.IsWlanConnectionProfile() &&
            profile.GetNetworkConnectivityLevel() == Connectivity::NetworkConnectivityLevel::ConstrainedInternetAccess;
    } catch (...) {}
    state.displays.clear();
    for (const auto& item : adjustable) state.displays.push_back({item.device, item.name});
    if (!adjustable.empty()) {
        const auto found = std::find_if(adjustable.begin(), adjustable.end(), [&](const auto& a) { return a.device == display; });
        const auto& chosen = found != adjustable.end() ? *found : adjustable.front();
        state.brightnessAvailable = true;
        state.display = chosen.device;
        state.brightness = chosen.level;
    } else {
        state.brightnessAvailable = false;
        state.display.clear();
        state.brightness = 0;
    }
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.BatteryLifePercent != 255 && !(power.BatteryFlag & 128)) {
        state.batteryAvailable = true;
        state.battery = power.BatteryLifePercent;
        state.charging = (power.BatteryFlag & BATTERY_FLAG_CHARGING) || power.ACLineStatus == 1;
    } else {
        state.batteryAvailable = false;
        state.battery = 0;
        state.charging = false;
    }
    // Checked on every read and cheaply: the taskbar exists. Finding the
    // overflow button (UI Automation, slow, and not ready while Explorer
    // starts) waits for the click, so the row never appears late.
    state.trayAvailable = FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
    if (refreshSlow) { slowState = state; slowAt = now; haveSlow = true; }
    return state;
}

bool SetRadio(bool wifi, bool on) {
    bool ok = false;
    for (auto& radio : AllRadios())
        if (radio.Kind() == (wifi ? Radios::RadioKind::WiFi : Radios::RadioKind::Bluetooth)) ok = SetState(radio, on) || ok;
    if (on) airplaneRestore.clear();
    return ok;
}
bool SetAirplane(bool on) {
    bool ok = false;
    auto radios = AllRadios();
    if (on) {
        airplaneRestore.clear();
        for (auto& radio : radios) {
            if (!Wireless(radio.Kind())) continue;
            if (radio.State() == Radios::RadioState::On) airplaneRestore.insert(std::wstring(radio.Name()));
            ok = SetState(radio, false) || ok;
        }
    } else {
        // Restore what airplane mode switched off, or everything when unknown.
        for (auto& radio : radios)
            if (Wireless(radio.Kind()) && (airplaneRestore.empty() || airplaneRestore.count(std::wstring(radio.Name()))))
                ok = SetState(radio, true) || ok;
        airplaneRestore.clear();
    }
    return ok;
}
bool SetHotspot(bool on) {
    std::wstring reason;
    const auto manager = Tethering(reason);
    if (!manager) return false;
    try {
        const auto result = on ? manager->StartTetheringAsync().get() : manager->StopTetheringAsync().get();
        return result.Status() == Operators::TetheringOperationStatus::Success;
    } catch (...) { return false; }
}
bool SetVolume(int percent) {
    const auto endpoint = Endpoint();
    return endpoint && SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(std::clamp(percent, 0, 100) / 100.f, nullptr)) &&
           (percent == 0 || SUCCEEDED(endpoint->SetMute(FALSE, nullptr)));
}
bool SetMute(bool muted) {
    const auto endpoint = Endpoint();
    return endpoint && SUCCEEDED(endpoint->SetMute(muted, nullptr));
}
bool SetOutput(const std::wstring& id) {
    State known;
    ReadAudio(known);
    if (std::none_of(known.outputs.begin(), known.outputs.end(), [&](const auto& o) { return o.id == id; })) return false;
    com_ptr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(PolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), policy.put_void())) || !policy)
        return false;
    bool ok = true;
    for (const auto role : {eConsole, eMultimedia, eCommunications}) ok = SUCCEEDED(policy->SetDefaultEndpoint(id.c_str(), role)) && ok;
    return ok;
}
SoundDetails ReadSoundDetails(const std::wstring& output) {
    SoundDetails result;
    if (output.empty()) return result;
    result.spatial = CachedSpatialFormat(output);
    VisitSessions(output, [&](const auto& id, IAudioSessionControl2* session, ISimpleAudioVolume* volume) {
        float level = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(volume->GetMasterVolume(&level)) && SUCCEEDED(volume->GetMute(&muted))) {
            const bool system = session->IsSystemSoundsSession() == S_OK;
            result.sessions.push_back({id, system ? L"" : CachedSessionName(session, id),
                static_cast<int>(std::lround(level * 100)), muted != FALSE, system});
        }
        return false;
    });
    return result;
}
bool SetSessionVolume(const std::wstring& id, int percent) {
    return VisitSessions({}, [&](const auto& current, auto*, ISimpleAudioVolume* volume) {
        return current == id && SUCCEEDED(volume->SetMasterVolume(std::clamp(percent, 0, 100) / 100.f, nullptr)) &&
            (percent <= 0 || SUCCEEDED(volume->SetMute(FALSE, nullptr)));
    });
}
bool SetSessionMute(const std::wstring& id, bool muted) {
    return VisitSessions({}, [&](const auto& current, auto*, ISimpleAudioVolume* volume) {
        return current == id && SUCCEEDED(volume->SetMute(muted, nullptr));
    });
}
bool SetBrightness(const std::wstring& display, int percent) {
    percent = std::clamp(percent, 0, 100);
    for (auto& item : adjustable)
        if (item.device == display) {
            const bool ok = item.wmi ? WmiWrite(percent) : DdcWrite(display, percent);
            if (ok) item.level = percent;
            return ok;
        }
    return false;
}
HWND OpenTrayOverflow(POINT anchor) {
    const auto started=GetTickCount64();
    const auto finish=[started](HWND result,const char* stage){diag::Log("control-center-tray",std::string(stage)+(result?" success":" failed")+" elapsed-ms="+std::to_string(GetTickCount64()-started));return result;};
    const HWND tray=FindWindowW(L"Shell_TrayWnd",nullptr);
    if(!tray)return finish(nullptr,"taskbar-missing");
    HWND overflow=VisibleOverflow();
    bool invoked=false;
    if(!overflow){
        if(const HWND chevron=Win10Chevron())
            invoked=SendMessageTimeoutW(chevron,BM_CLICK,0,0,SMTO_ABORTIFHUNG,500,nullptr)!=0;
        else {
            const HRESULT apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if(SUCCEEDED(apartment)||apartment==RPC_E_CHANGED_MODE){
                {
                    const auto invoke=Win11Chevron(tray);
                    invoked=invoke&&SUCCEEDED(invoke->Invoke());
                }
                if(SUCCEEDED(apartment))CoUninitialize();
            }
        }
        // Explorer may have finished opening during Invoke; do not sleep first.
        if(invoked){
            const auto deadline=GetTickCount64()+1200;
            while(!(overflow=VisibleOverflow())&&GetTickCount64()<deadline)Sleep(12);
        }
    }
    if(!overflow)return finish(nullptr,invoked?"tray-open-unconfirmed":"overflow-button-unavailable");
    if(PlaceOverflow(overflow,anchor,true)==Placement::Failed)return finish(nullptr,"overflow-position");
    SetForegroundWindow(overflow);
    return finish(VisibleTrayWindow(overflow)?overflow:nullptr,"overflow-visible");
}

void TrackTrayOverflow(HWND overflow, POINT anchor) {
    DWORD process = 0;
    const DWORD thread = GetWindowThreadProcessId(overflow, &process);
    if (!thread) return;
    const auto generation = ++overflowGeneration;
    OverflowWatch watch{overflow};
    currentOverflow = &watch;
    const auto hook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                       OverflowEvent, process, thread, WINEVENT_OUTOFCONTEXT);
    unsigned corrections = 0;
    while (!watch.dismissed && generation == overflowGeneration) {
        if (watch.layoutChanged) {
            watch.layoutChanged = false;
            if (!VisibleTrayWindow(overflow)) break;
            const auto placement = PlaceOverflow(overflow, anchor, false);
            if (placement == Placement::Failed) break;
            if (placement == Placement::Moved) ++corrections;
        }
        // Location events wake the worker immediately. The timeout also covers
        // missed notifications and builds of Explorer that cloak instead of hide.
        const auto wait = MsgWaitForMultipleObjectsEx(0, nullptr, hook ? 250 : 32, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_FAILED) break;
        if (wait == WAIT_TIMEOUT) watch.layoutChanged = true;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { watch.dismissed = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hook) UnhookWinEvent(hook);
    currentOverflow = nullptr;
    if (corrections) diag::Log("control-center-tray", "overflow-realigned count=" + std::to_string(corrections));
}
}  // namespace lume::platform::windows::control_center
