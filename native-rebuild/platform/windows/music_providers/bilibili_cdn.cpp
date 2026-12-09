// Range reader for one Bilibili CDN video track.
//
// The CDN requires Referer/UA and answers 403 without them, so this replays the
// same headers the mod's Node proxy sends. Each Read() opens its own request:
// the CDN closes connections aggressively, and a pooled connection that dies
// mid-stream is far harder to recover from than a fresh one.

#include "platform/windows/music_providers/bilibili_cdn.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace lume::music::mv {
namespace {

constexpr std::size_t kMaxBlock = 64 * 1024;
// A 4K/HDR music video is easily over half a gigabyte, and a long one can pass a
// gigabyte, so this must clear the media server's own ceiling (it accepts the same
// figure) or the reader refuses tracks the server would serve. It used to be
// 512 MiB, and anything above it was reported as "unreachable" -- a size limit
// disguised as a network failure.
constexpr std::uint64_t kMaxTrackBytes = 2ull * 1024 * 1024 * 1024;

struct Internet {
    HINTERNET value = nullptr;
    ~Internet() { if (value) WinHttpCloseHandle(value); }
};

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// One request against the track URL. `range` is empty for the initial probe.
struct Response {
    unsigned status = 0;
    std::uint64_t total = 0;
    std::string body;
    bool ok = false;
    bool expired = false;
    // The server answered with a size this reader will not stream. Kept separate
    // from `expired` and from a plain failure so the caller can say so.
    bool oversized = false;
};

Response Request(const std::string& url, std::uint64_t first, std::uint64_t last) {
    Response result;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    const auto wide = Wide(url);
    if (wide.empty() || !WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) return result;
    if (parts.dwUserNameLength || parts.dwPasswordLength || !parts.dwHostNameLength) return result;
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && parts.nScheme != INTERNET_SCHEME_HTTP) return result;

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    Internet session{WinHttpOpen(L"LumeMvCdn/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) return result;
    // The CDN can be slow to first byte on a cold PCDN node.
    WinHttpSetTimeouts(session.value, 8000, 8000, 8000, 15000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    Internet connection{WinHttpConnect(session.value, host.c_str(), parts.nPort, 0)};
    if (!connection.value) return result;
    Internet handle{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)};
    if (!handle.value) return result;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(handle.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));

    // Exactly the headers the mod's proxy replays; without them the CDN is 403.
    std::wstring headers =
        L"Referer: https://www.bilibili.com/\r\n"
        L"Origin: https://www.bilibili.com\r\n"
        L"Accept: */*\r\n"
        L"Accept-Encoding: identity\r\n"
        L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        L"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36\r\n";
    if (last >= first) {
        headers += L"Range: bytes=" + std::to_wstring(first) + L"-" + std::to_wstring(last) + L"\r\n";
    }

    if (!WinHttpSendRequest(handle.value, headers.c_str(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(handle.value, nullptr)) return result;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return result;
    result.status = status;
    // A dead signature is a distinct outcome: the caller must re-resolve, not retry.
    if (status == 403 || status == 404 || status == 410) { result.expired = true; return result; }
    if (status != 200 && status != 206) return result;

    // Content-Range: bytes a-b/total gives the authoritative size.
    bool oversized = false;
    {
        wchar_t buffer[256]{};
        DWORD bytes = sizeof(buffer);
        if (WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_CONTENT_RANGE, WINHTTP_HEADER_NAME_BY_INDEX,
                buffer, &bytes, WINHTTP_NO_HEADER_INDEX)) {
            unsigned long long start = 0, end = 0, total = 0;
            wchar_t trailing = 0;
            if (swscanf_s(buffer, L"bytes %llu-%llu/%llu%c", &start, &end, &total, &trailing, 1u) == 3 && total > 0) {
                if (total <= kMaxTrackBytes) result.total = total;
                else oversized = true;
            }
        }
    }
    if (!result.total) {
        wchar_t buffer[64]{};
        DWORD bytes = sizeof(buffer);
        if (WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                buffer, &bytes, WINHTTP_NO_HEADER_INDEX)) {
            unsigned long long total = 0;
            if (swscanf_s(buffer, L"%llu", &total) == 1 && total > 0) {
                if (total <= kMaxTrackBytes) result.total = total;
                else oversized = true;
            }
        }
    }
    // A track the server would serve but this reader refuses is a distinct
    // outcome: reporting it as a dead network made "too big" look like "offline".
    if (!result.total) {
        result.oversized = oversized;
        return result;
    }

    // Read at most the requested window.
    const auto limit = last >= first ? static_cast<std::size_t>(std::min<std::uint64_t>(last - first + 1, kMaxBlock))
                                     : kMaxBlock;
    result.body.reserve(std::min<std::size_t>(limit, 16 * 1024));
    while (result.body.size() < limit) {
        DWORD got = 0;
        char chunk[8192];
        const auto want = static_cast<DWORD>(std::min<std::size_t>(sizeof(chunk), limit - result.body.size()));
        if (!WinHttpReadData(handle.value, chunk, want, &got)) return Response{};
        if (!got) break;
        result.body.append(chunk, got);
    }
    result.ok = !result.body.empty();
    return result;
}

}  // namespace

struct CdnReader::Impl {
    std::string url;
    std::mutex mutex;
};

CdnReader::~CdnReader() = default;

std::shared_ptr<CdnReader> CdnReader::Open(const std::string& url, std::string& error) {
    error.clear();
    if (url.size() > 4096 || url.rfind("https://", 0) != 0 || url.find_first_of("\r\n \\") != std::string::npos) {
        error = "bad-url";
        return {};
    }
    // Probe the first block; this both validates the signature and yields the size.
    // Retried: the CDN hands out cold PCDN nodes, and a first-byte timeout on one
    // of those is routine. Giving up after a single attempt turns a working video
    // into a black picture the user blames on the app. An expired signature is a
    // different story -- no amount of retrying helps, so that returns at once.
    // Neither does an oversized track: the size will not change on a second try.
    Response probe;
    for (int attempt = 0; attempt < 3; ++attempt) {
        probe = Request(url, 0, kMaxBlock - 1);
        if (probe.ok && probe.total) break;
        if (probe.expired || probe.oversized) break;
        if (attempt < 2) Sleep(250u << attempt);
    }
    if (probe.oversized) {
        error = "too-large";
        return {};
    }
    if (!probe.ok) {
        error = probe.expired ? "expired" : "unreachable";
        return {};
    }
    if (!probe.total) {
        error = "no-size";
        return {};
    }
    std::shared_ptr<CdnReader> reader(new CdnReader());
    reader->impl_ = std::make_unique<Impl>();
    reader->impl_->url = url;
    reader->size_ = probe.total;
    return reader;
}

bool CdnReader::Read(std::uint64_t offset, char* buffer, std::size_t capacity, std::size_t& read) {
    read = 0;
    if (!buffer && capacity) return false;
    if (!impl_ || !capacity || offset >= size_) return offset == size_ && !capacity;
    const auto count = std::min<std::size_t>(capacity, kMaxBlock);
    const auto last = std::min<std::uint64_t>(size_ - 1, offset + count - 1);
    // Same reasoning as Open(): one flaky response on a long stream must not end
    // playback. An expired signature is reported immediately so the caller can
    // re-resolve instead of serving silence.
    Response response;
    for (int attempt = 0; attempt < 2; ++attempt) {
        response = Request(impl_->url, offset, last);
        if (response.ok || response.expired) break;
        if (attempt == 0) Sleep(120);
    }
    if (response.expired) {
        expired_ = true;
        return false;
    }
    if (!response.ok) return false;
    // A short read is fine (the server may return less than asked); the media
    // server loops until it has the range it needs.
    read = std::min<std::size_t>(response.body.size(), capacity);
    std::memcpy(buffer, response.body.data(), read);
    return read > 0;
}

}  // namespace lume::music::mv
