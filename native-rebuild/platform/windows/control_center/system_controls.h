#pragma once
#include <windows.h>
#include <optional>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {
// Every control reports whether this computer has it; the panel hides or
// explains what is missing instead of failing. All functions block (DDC/CI,
// WinRT radios, tethering) and belong on a worker thread with COM initialized.
struct Choice { std::wstring id, name; };
struct AudioSession {
    std::wstring id, name;
    int volume = 0;
    bool muted = false, system = false;
};
struct SoundDetails {
    std::wstring spatial; // empty if the driver cannot report the format
    std::vector<AudioSession> sessions;
};
struct Radio { bool available = false, on = false; };
struct State {
    Radio wifi, bluetooth;
    std::optional<bool> wifiAdapter; // unknown when adapter enumeration failed
    std::wstring ssid;            // connected Wi-Fi network, empty when none
    int signal = 0;               // 0-100
    bool ethernet = false;        // a wired connection is up
    // Mobile hotspot. available=false: reason explains (no network, unsupported).
    bool hotspotAvailable = false, hotspotOn = false;
    std::wstring hotspotReason;
    // Lume's airplane mode: every radio off. Windows has no public API for the
    // system airplane switch; available needs at least one radio.
    bool airplaneAvailable = false, airplaneOn = false;
    bool audioAvailable = false, muted = false;
    int volume = 0;               // 0-100
    std::wstring output;          // default render endpoint id
    std::vector<Choice> outputs;
    bool brightnessAvailable = false;
    int brightness = 0;           // 0-100 of the selected display
    std::wstring display;         // GDI device name, for example \\.\DISPLAY1
    std::vector<Choice> displays; // only displays whose brightness can be set
    bool batteryAvailable = false, charging = false;
    int battery = 0;
    bool trayAvailable = false;   // the taskbar notification overflow can be opened
    // A connected WLAN is behind a captive portal: Windows reports constrained
    // Internet access until the user completes the web sign-in.
    bool captivePortal = false;
};
// display: selected display (empty picks the first adjustable one).
// readBrightness=false keeps the cached value (DDC/CI reads are slow).
// allowCached lets the 2 s panel poll reuse slow fields (radios, adapters,
// tethering and the output list); actions pass false for a fresh snapshot.
State Read(const std::wstring& display, bool readBrightness, bool allowCached = false);
bool SetRadio(bool wifi, bool on);
bool SetAirplane(bool on);
bool SetHotspot(bool on);
bool SetVolume(int percent);
bool SetMute(bool muted);
bool SetOutput(const std::wstring& id);
SoundDetails ReadSoundDetails(const std::wstring& output);
// Drops the cached spatial-audio lookup (panel reopened or sound page entered).
void InvalidateSoundDetailsCache();
bool SetSessionVolume(const std::wstring& id, int percent);
bool SetSessionMute(const std::wstring& id, bool muted);
bool SetBrightness(const std::wstring& display, int percent);
// Open and position the overflow. Keep the same worker alive to correct any
// later Explorer layout passes until this particular popup is dismissed.
HWND OpenTrayOverflow(POINT anchor);
void TrackTrayOverflow(HWND overflow, POINT anchor);
}  // namespace lume::platform::windows::control_center
