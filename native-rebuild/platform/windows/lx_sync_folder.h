#pragma once
#include <windows.h>
#include <string>
#include <utility>

namespace lume::platform::windows {
// Native-only preference: filesystem paths never cross the page bridge.
class LxSyncFolder final {
public:
    explicit LxSyncFolder(std::wstring key = L"Software\\Lume\\LXSync") : key_(std::move(key)) {}
    std::wstring Read() const {
        wchar_t value[32768]{};
        DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, key_.c_str(), L"MusicFolder", RRF_RT_REG_SZ,
                         nullptr, value, &size) != ERROR_SUCCESS) return {};
        return Directory(value) ? std::wstring(value) : std::wstring{};
    }
    bool Save(const std::wstring& folder) const {
        if (folder.size() >= 32768 || folder.find(L'\0') != std::wstring::npos || !Directory(folder.c_str())) return false;
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, key_.c_str(), 0, nullptr, 0, KEY_SET_VALUE,
                            nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
        const auto result = RegSetValueExW(key, L"MusicFolder", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(folder.c_str()), static_cast<DWORD>((folder.size()+1)*sizeof(wchar_t)));
        RegCloseKey(key);
        return result == ERROR_SUCCESS;
    }
private:
    static bool Directory(const wchar_t* folder) {
        const auto attributes = GetFileAttributesW(folder);
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    }
    std::wstring key_;
};
}
