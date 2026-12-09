#pragma once
#include "core/music/music_mv.h"
#include "core/music/music_mv_throttle.h"
#include "core/music/music_provider_account.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::music::mv {

// Bilibili MV lookup, ported from bili-mv-window 2.1.9 (index.cjs).
// The MIT License (MIT) Copyright (c) 2026 junxiang255
//
// This is its own transport, not a music provider: the account enum feeds a UI
// that asserts exactly three providers, and this feature has no account. The
// transport below reaches one fixed host (api.bilibili.com); the CDN is reached
// later through the local media proxy, never from here.

// Same cancellation contract as the account transports.
using Cancelled = auth::Cancelled;
using Json = auth::Json;

struct HttpRequest {
    // Absolute https URL. The transport rejects any host but the fixed one.
    std::string url;
    std::map<std::string, std::string> headers;
    std::size_t maxResponse = 512 * 1024;
};

struct HttpResponse {
    unsigned status = 0;
    std::string body;
    // Set-Cookie values, as they arrived. Only the sign-in flow reads these; the
    // resolve flow never sees a cookie in a response.
    std::vector<std::string> cookies;
};

using Exchange = std::function<HttpResponse(const HttpRequest&, const Cancelled&)>;

// Anonymous access: no cookie is read or sent, which caps the track at 480P.
// Signed-in access is a later phase and would need its own credential lease.

// The fixed wbi permutation table (public algorithm, stable for years).
inline constexpr int kWbiMixinKeyTable[64] = {
    46, 47, 18, 2, 53, 8, 23, 32, 15, 50, 10, 31, 58, 3, 45, 35,
    27, 43, 5, 49, 33, 9, 42, 19, 29, 28, 14, 39, 12, 38, 41, 13,
    37, 48, 7, 16, 24, 55, 40, 61, 26, 17, 0, 1, 60, 51, 30, 4,
    22, 25, 54, 21, 56, 59, 6, 63, 57, 62, 11, 36, 20, 34, 44, 52};

// imgKey + subKey -> 32-char mixin key.
std::string WbiMixinKey(std::string_view imgKey, std::string_view subKey);

// Percent-encoding for a query value: unreserved characters pass through.
std::string PercentEncode(std::string_view value);

// Sorted, URL-encoded query with wts and w_rid appended. `params` is an ordered
// list so duplicate names stay explicit; the caller supplies no wts/w_rid.
std::string WbiSign(const std::vector<std::pair<std::string, std::string>>& params,
                    std::string_view mixinKey, std::int64_t unixSeconds);

// The two wbi keys out of nav's `wbi_img` URLs: the file stem of each path.
bool WbiKeysFromNav(const Json& nav, std::string& imgKey, std::string& subKey);

// Search hit list out of `wbi/search/type`. Malformed rows are skipped.
std::vector<Candidate> ParseSearchResults(const Json& response);

struct VideoMeta {
    std::string cid;
    std::string title;
    std::string author;
    double durationSec = 0;
    std::string cover;
};
bool ParseVideoMeta(const Json& response, VideoMeta&);

// Video-only DASH tracks out of `player/playurl` with fnval=16. Audio tracks are
// ignored on purpose: Bilibili keeps them in separate files, which is exactly
// what makes a silent MV possible.
std::vector<VideoTrack> ParsePlayUrlTracks(const Json& response);

// Keyword cleanup before searching: drops bracketed asides, edition tails and
// featured-artist suffixes so the query is the song, not the edition.
std::string SearchableTitle(std::string_view raw);

struct ResolvedMv {
    std::string bvid;
    std::string cid;
    std::string title;
    std::string author;
    double durationSec = 0;
    VideoTrack track;
};

enum class MvError { None, Network, Service, Empty, Unsupported, Cancelled };

struct MvResult {
    bool ok = false;
    ResolvedMv value;
    MvError error = MvError::None;
    // Provider-side detail: "search-service--412", "view-no-cid", ...
    std::string detail;
};

struct MvOptions {
    // Highest qn to request. 0 means the anonymous ceiling (480P).
    int qualityCap = 0;
    int pageSize = 24;
    // Optional rate control. Null means "no throttle", which is only correct for
    // tests; production must pass one or Bilibili starts answering -1200.
    SearchThrottle* throttle = nullptr;
    // Signed-in cookie header ("SESSDATA=...; bili_jct=..."), empty when anonymous.
    // Carrying it raises the reachable quality and unlocks member-only videos; it
    // is never logged, echoed to a page, or stored in a resolved result.
    std::string cookie;
};

// Ranked candidates only; no playurl round trip.
MvResult SearchMv(const Want&, const MvOptions&, const Cancelled&, const Exchange&,
                  std::vector<Ranked>&);

// Search, then resolve the best match's video-only stream. Never throws.
MvResult ResolveMv(const Want&, const MvOptions&, const Cancelled&, const Exchange&);

// Resolve one known video by bvid, skipping search entirely. This is what the
// picker uses: the user already chose the video, so re-running the matcher would
// only risk selecting something else.
MvResult ResolveBvid(std::string_view bvid, const MvOptions&, const Cancelled&, const Exchange&);

// Production transport: one WinHTTP GET, https://api.bilibili.com only.
HttpResponse SendBilibili(const HttpRequest&, const Cancelled&);

}  // namespace lume::music::mv
