// Local probe: proves the resolved DASH video track is actually fetchable.
//
// This is the one assumption Phase 2 depends on. Bilibili's CDN enforces a
// Referer/UA check, so a <video> tag cannot load the URL directly; a proxy must
// replay those headers. This probe fetches a few KB through two paths and reports
// which one the CDN accepts.
//
// Usage: lume-music-mv-probe-stream [song]

#include "platform/windows/music_providers/bilibili_mv.h"
#include "core/music/music_mv.h"

#include <windows.h>
#include <winhttp.h>

#include <iostream>
#include <string>
#include <vector>

namespace {

using lume::music::mv::ResolveMv;
using lume::music::mv::SendBilibili;
using lume::music::mv::Want;

struct Internet {
    HINTERNET value = nullptr;
    ~Internet() { if (value) WinHttpCloseHandle(value); }
};

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// One ranged GET with an explicit header set. Returns status and byte count.
struct Fetch {
    unsigned status = 0;
    std::size_t bytes = 0;
    std::string error;
};

Fetch TryFetch(const std::string& url, bool withHeaders, std::size_t want = 65536) {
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
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;

    Internet session{WinHttpOpen(L"LumeMvProbe/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) { result.error = "open"; return result; }
    WinHttpSetTimeouts(session.value, 8000, 8000, 8000, 8000);
    Internet connection{WinHttpConnect(session.value, host.c_str(), parts.nPort, 0)};
    if (!connection.value) { result.error = "connect"; return result; }
    Internet handle{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)};
    if (!handle.value) { result.error = "request"; return result; }

    std::wstring headers;
    headers += L"Range: bytes=0-" + std::to_wstring(want - 1) + L"\r\n";
    if (withHeaders) {
        // What the mod's local proxy replays.
        headers += L"Referer: https://www.bilibili.com/\r\n";
        headers += L"Origin: https://www.bilibili.com\r\n";
        headers += L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                   L"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36\r\n";
    }
    if (!WinHttpSendRequest(handle.value, headers.c_str(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(handle.value, nullptr)) {
        result.error = "send";
        return result;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        result.error = "status";
        return result;
    }
    result.status = status;
    if (status != 200 && status != 206) return result;
    // Read whatever the server sends, bounded.
    std::size_t total = 0;
    for (;;) {
        DWORD got = 0;
        char buffer[8192];
        if (!WinHttpReadData(handle.value, buffer, sizeof(buffer), &got) || !got) break;
        total += got;
        if (total >= want) break;
    }
    result.bytes = total;
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    const char* title = argc > 1 ? argv[1] : "晴天";
    const char* artist = argc > 2 ? argv[2] : "周杰伦";

    Want want;
    want.title = title;
    want.artist = artist;
    want.durationMs = 269000;

    std::cout << "resolving " << title << " - " << artist << " ...\n";
    const auto result = ResolveMv(want, {}, {}, SendBilibili);
    if (!result.ok) {
        std::cout << "resolve failed: " << result.detail << '\n';
        return 1;
    }
    std::cout << "  bvid   " << result.value.bvid << '\n';
    std::cout << "  track  " << result.value.track.width << "x" << result.value.track.height
              << " codecid=" << result.value.track.codecid << '\n';

    // The exact test: same URL, with and without the anti-hotlink headers.
    std::cout << "\nfetching first 64 KiB of the video track:\n";
    const auto bare = TryFetch(result.value.track.url, false);
    std::cout << "  without Referer/UA : status=" << bare.status << " bytes=" << bare.bytes;
    if (!bare.error.empty()) std::cout << " error=" << bare.error;
    std::cout << '\n';

    const auto proxied = TryFetch(result.value.track.url, true);
    std::cout << "  with Referer/UA    : status=" << proxied.status << " bytes=" << proxied.bytes;
    if (!proxied.error.empty()) std::cout << " error=" << proxied.error;
    std::cout << '\n';

    if (proxied.bytes > 0) {
        std::cout << "\nVERDICT: the proxy path works; a media server replaying these "
                     "headers can serve this track.\n";
        return 0;
    }
    std::cout << "\nVERDICT: the CDN refused even with headers; Phase 2 needs a different "
                 "approach.\n";
    return 1;
}
