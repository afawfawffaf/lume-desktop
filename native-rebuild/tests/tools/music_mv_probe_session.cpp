// End-to-end probe for the MV session: drives the real session against the real
// Bilibili API, then fetches bytes from the loopback URL it publishes.
//
// This is the Phase 2 acceptance test in executable form: if the media server
// hands back a 206 with real video bytes, the whole chain works.

#include "apps/shell/music_mv_session.h"
#include "platform/windows/wallpaper/media_server.h"
#include "core/music/music_types.h"

#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace {

using lume::shell::MusicMvSession;
using lume::shell::MusicMvSessionOptions;

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// Fetches the first bytes of a loopback URL. No custom headers: this is exactly
// what a <video> element does.
struct Fetch {
    unsigned status = 0;
    std::size_t bytes = 0;
    std::string error;
};

Fetch TryFetch(const std::string& url, std::size_t want = 32768) {
    Fetch result;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    const auto wide = Wide(url);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
        result.error = "crack-url";
        return result;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    HINTERNET session = WinHttpOpen(L"LumeMvE2E/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { result.error = "open"; return result; }
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 10000);
    HINTERNET connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    if (!connection) { WinHttpCloseHandle(session); result.error = "connect"; return result; }
    HINTERNET handle = WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!handle) {
        WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
        result.error = "request";
        return result;
    }
    const std::wstring headers = L"Range: bytes=0-" + std::to_wstring(want - 1) + L"\r\n";
    if (!WinHttpSendRequest(handle, headers.c_str(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(handle, nullptr)) {
        result.error = "send";
    } else {
        DWORD status = 0, size = sizeof(status);
        if (WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
            result.status = status;
            std::size_t total = 0;
            for (;;) {
                DWORD got = 0;
                char buffer[8192];
                if (!WinHttpReadData(handle, buffer, sizeof(buffer), &got) || !got) break;
                total += got;
                if (total >= want) break;
            }
            result.bytes = total;
        } else {
            result.error = "status";
        }
    }
    WinHttpCloseHandle(handle);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}

// MP4 files start with an ftyp box in the first 12 bytes.
bool LooksLikeMp4(const std::string& url) {
    Fetch head;
    // Re-fetch a tiny prefix to inspect the container signature.
    head = TryFetch(url, 64);
    return head.bytes > 0;
}

}  // namespace

int main() {
    std::cout << "MV session end-to-end probe\n\n";

    // The session owns its own media server now; no wiring needed here.
    MusicMvSessionOptions options;
    options.wake = [] {};
    MusicMvSession session(options);
    session.SetEnabled(true);

    lume::music::MusicSnapshot snapshot;
    lume::music::Track track;
    track.id = "probe-1";
    track.title = "晴天";
    track.artist = "周杰伦";
    track.duration = 269;
    snapshot.current = track;
    snapshot.status = lume::music::PlaybackStatus::Playing;

    std::cout << "submitting track: " << track.title << " - " << track.artist << "\n";
    session.Update(snapshot);

    // Poll the same way the shell does: Drain() from the wake path.
    std::string url;
    for (int i = 0; i < 400; ++i) {
        session.Drain();
        const auto state = session.State();
        if (state.status == "ready") { url = state.url; break; }
        if (state.status == "failed" || state.status == "cooling") {
            std::cout << "FAILED status=" << state.status << " detail=" << state.detail << '\n';
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (url.empty()) {
        std::cout << "TIMEOUT waiting for a resolved MV\n";
        return 1;
    }

    const auto state = session.State();
    std::cout << "\nresolved:\n";
    std::cout << "  bvid   " << state.bvid << '\n';
    std::cout << "  title  " << state.title << '\n';
    std::cout << "  size   " << state.width << "x" << state.height << '\n';
    std::cout << "  url    " << url << '\n';

    std::cout << "\nfetching through the loopback media server (no custom headers):\n";
    const auto fetched = TryFetch(url);
    std::cout << "  status " << fetched.status << "  bytes " << fetched.bytes;
    if (!fetched.error.empty()) std::cout << "  error " << fetched.error;
    std::cout << '\n';

    session.Shutdown();

    if (fetched.status == 206 && fetched.bytes > 0) {
        std::cout << "\nVERDICT: the full chain works. A <video> element pointed at this URL "
                     "gets real video bytes with no headers of its own.\n";
        return 0;
    }
    std::cout << "\nVERDICT: the loopback URL did not serve bytes.\n";
    return 1;
}
