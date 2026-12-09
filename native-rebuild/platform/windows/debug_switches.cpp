#include "platform/windows/debug_switches.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <cwctype>

namespace lume::platform::windows::debug_switches {
namespace {

// Reads the process command line once. The shell never re-executes itself, so a
// cached answer is correct for the process lifetime and avoids re-parsing on
// every WebView the app creates.
struct Parsed {
    int port = 0;
    bool parsed = false;
};

const Parsed& Read() {
    static const Parsed result = [] {
        Parsed parsed;
        int count = 0;
        auto** argv = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!argv) return parsed;
        constexpr wchar_t prefix[] = L"--remote-debugging-port=";
        const auto length = static_cast<int>(wcslen(prefix));
        for (int i = 1; i < count; ++i) {
            if (!argv[i]) continue;
            if (_wcsnicmp(argv[i], prefix, static_cast<std::size_t>(length)) != 0) continue;
            const auto value = argv[i] + length;
            if (!*value) continue;
            // Only a plain decimal port; anything else is a typo, not a port.
            wchar_t* end = nullptr;
            const auto parsedPort = std::wcstol(value, &end, 10);
            if (!end || *end != L'\0' || parsedPort <= 0 || parsedPort > 65535) continue;
            parsed.port = static_cast<int>(parsedPort);
            break;
        }
        LocalFree(argv);
        parsed.parsed = true;
        return parsed;
    }();
    return result;
}

}  // namespace

int RemoteDebuggingPort() { return Read().port; }

std::wstring AdditionalBrowserArguments() {
    const auto port = RemoteDebuggingPort();
    if (port <= 0) return {};
    // Only the port switch. WebView2 rejects an arguments string it cannot parse,
    // and a rejected string fails environment creation outright, so nothing
    // optional goes in here. WebView2 already binds DevTools to loopback by
    // default; --remote-debugging-address is not a switch it accepts.
    return L"--remote-debugging-port=" + std::to_wstring(port);
}

}  // namespace lume::platform::windows::debug_switches
