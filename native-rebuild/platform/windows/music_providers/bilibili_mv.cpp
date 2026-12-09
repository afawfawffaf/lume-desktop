// Protocol port of bili-mv-window 2.1.9 (index.cjs): wbi signing, search, view
// and playurl.
// The MIT License (MIT) Copyright (c) 2026 junxiang255
//
// Deliberate differences from the original, all noted where they happen:
//   - one search round instead of three or four. The upstream author's last
//     commit is a fix for exactly that: multi-round search tripled the request
//     volume and tripped Bilibili's rate limit after a few songs.
//   - no AI re-ranking (needs a user-supplied DeepSeek key and ships the song
//     name to a third party).
//   - no durl fallback: durl is a muxed file that carries audio, which defeats
//     the point of a silent MV.
//
// Encoding and MD5 are implemented here rather than reused from
// music_provider_crypto.cpp: that file belongs to the account library above this
// layer, and this feature has no account.

#include "platform/windows/music_providers/bilibili_mv.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>

namespace lume::music::mv {
namespace {

constexpr std::size_t kMaxSearchResponse = 1024 * 1024;
constexpr std::size_t kMaxViewResponse = 256 * 1024;
constexpr std::size_t kMaxPlayUrlResponse = 512 * 1024;

}  // namespace

// Both hosts are named here, outside the anonymous namespace, because the
// transport that admits them lives further down the file.
constexpr char kApiHost[] = "api.bilibili.com";
// Sign-in lives on its own host; the transport admits exactly these two.
constexpr char kPassportHost[] = "passport.bilibili.com";

namespace {

std::string Text(const auth::Json& value, const char* key, std::size_t max = 512) {
    const auto found = value.find(key);
    if (found == value.end() || !found->is_string()) return {};
    const auto text = found->get<std::string>();
    if (text.size() > max) return {};
    return text;
}

// Some endpoints spell a field in both camelCase and snake_case.
std::string Either(const auth::Json& value, const char* camel, const char* snake, std::size_t max = 4096) {
    auto text = Text(value, camel, max);
    if (text.empty()) text = Text(value, snake, max);
    return text;
}

bool Integer(const auth::Json& value, const char* key, std::int64_t& out) {
    const auto found = value.find(key);
    if (found == value.end()) return false;
    if (found->is_number_integer()) { out = found->get<std::int64_t>(); return true; }
    if (found->is_number_unsigned()) { out = static_cast<std::int64_t>(found->get<std::uint64_t>()); return true; }
    if (found->is_number_float()) {
        const auto raw = found->get<double>();
        if (!std::isfinite(raw)) return false;
        out = static_cast<std::int64_t>(raw);
        return true;
    }
    if (found->is_string()) {
        const auto text = found->get<std::string>();
        if (text.empty() || text.size() > 20) return false;
        std::size_t index = 0;
        if (text[0] == '-') ++index;
        if (index == text.size()) return false;
        for (std::size_t i = index; i < text.size(); ++i)
            if (text[i] < '0' || text[i] > '9') return false;
        try { out = std::stoll(text); } catch (...) { return false; }
        return true;
    }
    return false;
}

}  // namespace

// Public: the QR sign-in module encodes query values with the same rules.
std::string PercentEncode(std::string_view input) {    constexpr char alphabet[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size());
    for (const unsigned char c : input) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else { out += '%'; out += alphabet[c >> 4]; out += alphabet[c & 15]; }
    }
    return out;
}

namespace {

// The wbi algorithm strips `!'()*` from each value before encoding, matching
// encodeURIComponent's unescaped set.
std::string SignValue(std::string_view input) {
    std::string stripped;
    stripped.reserve(input.size());
    for (const char c : input) {
        if (c == '!' || c == '\'' || c == '(' || c == ')' || c == '*') continue;
        stripped += c;
    }
    return PercentEncode(stripped);
}

std::string Md5Hex(std::string_view input) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 16> digest{};
    const auto close = [&] {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    };
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_MD5_ALGORITHM, nullptr, 0) < 0) return {};
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0) { close(); return {}; }
    const auto data = reinterpret_cast<PUCHAR>(const_cast<char*>(input.data()));
    if (BCryptHashData(hash, data, static_cast<ULONG>(input.size()), 0) < 0) { close(); return {}; }
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) { close(); return {}; }
    close();
    constexpr char alphabet[] = "0123456789abcdef";
    std::string out;
    out.reserve(digest.size() * 2);
    for (const unsigned char byte : digest) { out += alphabet[byte >> 4]; out += alphabet[byte & 15]; }
    return out;
}

// One GET against a fixed api.bilibili.com path. The URL is assembled here from a
// compile-time path, so neither a caller nor a response can redirect the host.
// `cookie` is empty when anonymous; when present it is the whole Cookie header.
auth::Json Get(const char* path, const std::string& query, std::size_t maxResponse,
               const char* referer, const Cancelled& cancelled, const Exchange& exchange,
               const std::string& cookie = {}) {
    HttpRequest request;
    request.url = std::string("https://") + kApiHost + path + (query.empty() ? "" : "?" + query);
    request.maxResponse = maxResponse;
    request.headers["User-Agent"] =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/131.0.0.0 Safari/537.36";
    request.headers["Referer"] = referer;
    request.headers["Accept"] = "application/json";
    if (!cookie.empty()) request.headers["Cookie"] = cookie;
    if (cancelled && cancelled()) throw std::runtime_error("cancelled");
    const auto response = exchange(request, cancelled);
    if (response.status < 200 || response.status >= 300) throw std::runtime_error("network");
    if (response.body.empty() || response.body.size() > maxResponse) throw std::runtime_error("invalid-response");
    try {
        return auth::Json::parse(response.body);
    } catch (...) {
        throw std::runtime_error("invalid-response");
    }
}

// code != 0 is a service error; -412 is the rate limiter and worth naming.
void CheckCode(const auth::Json& payload) {
    std::int64_t code = 0;
    if (!Integer(payload, "code", code)) throw std::runtime_error("invalid-response");
    if (code == 0) return;
    throw std::runtime_error("service-" + std::to_string(code));
}

std::string Stem(std::string_view url) {
    const auto slash = url.find_last_of('/');
    auto name = slash == std::string_view::npos ? url : url.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot != std::string_view::npos) name = name.substr(0, dot);
    if (name.empty() || name.size() > 64) return {};
    for (const char c : name) {
        const auto ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!ok) return {};
    }
    return std::string(name);
}

}  // namespace

std::string WbiMixinKey(std::string_view imgKey, std::string_view subKey) {
    std::string combined;
    combined.reserve(imgKey.size() + subKey.size());
    combined.append(imgKey);
    combined.append(subKey);
    std::string out;
    out.reserve(32);
    for (const int index : kWbiMixinKeyTable) {
        if (index < 0 || static_cast<std::size_t>(index) >= combined.size()) continue;
        out += combined[static_cast<std::size_t>(index)];
        if (out.size() == 32) break;
    }
    return out;
}

std::string WbiSign(const std::vector<std::pair<std::string, std::string>>& params,
                    std::string_view mixinKey, std::int64_t unixSeconds) {
    // wts is added, then the whole set is sorted by name and encoded.
    std::vector<std::pair<std::string, std::string>> all = params;
    all.emplace_back("wts", std::to_string(unixSeconds));
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string query;
    for (const auto& [name, value] : all) {
        if (!query.empty()) query += '&';
        query += PercentEncode(name);
        query += '=';
        query += SignValue(value);
    }
    return query + "&w_rid=" + Md5Hex(query + std::string(mixinKey));
}

bool WbiKeysFromNav(const auth::Json& nav, std::string& imgKey, std::string& subKey) {
    const auto data = nav.find("data");
    if (data == nav.end() || !data->is_object()) return false;
    const auto wbi = data->find("wbi_img");
    if (wbi == data->end() || !wbi->is_object()) return false;
    imgKey = Stem(Text(*wbi, "img_url"));
    subKey = Stem(Text(*wbi, "sub_url"));
    return !imgKey.empty() && !subKey.empty();
}

std::vector<Candidate> ParseSearchResults(const auth::Json& response) {
    std::vector<Candidate> out;
    const auto data = response.find("data");
    if (data == response.end() || !data->is_object()) return out;
    const auto result = data->find("result");
    if (result == data->end() || !result->is_array()) return out;
    out.reserve(std::min<std::size_t>(result->size(), 64));
    for (const auto& entry : *result) {
        if (!entry.is_object()) continue;
        if (Text(entry, "type", 16) != "video") continue;
        Candidate candidate;
        candidate.bvid = Text(entry, "bvid", 32);
        if (candidate.bvid.empty()) continue;
        candidate.title = StripTags(Text(entry, "title", 512));
        candidate.author = Text(entry, "author", 256);
        candidate.pic = Text(entry, "pic", 2048);
        // `duration` is "mm:ss" here and a plain number on other endpoints; keep
        // whatever arrived and let ParseDuration decide.
        const auto duration = entry.find("duration");
        if (duration != entry.end() && duration->is_number()) {
            std::int64_t seconds = 0;
            if (Integer(entry, "duration", seconds) && seconds >= 0) candidate.duration = std::to_string(seconds);
        } else {
            candidate.duration = Text(entry, "duration", 32);
        }
        std::int64_t play = 0;
        if (Integer(entry, "play", play) && play > 0) candidate.play = static_cast<std::uint64_t>(play);
        out.push_back(std::move(candidate));
    }
    return out;
}

bool ParseVideoMeta(const auth::Json& response, VideoMeta& meta) {
    const auto data = response.find("data");
    if (data == response.end() || !data->is_object()) return false;
    std::int64_t cid = 0;
    if (!Integer(*data, "cid", cid) || cid <= 0) {
        // Multi-part videos carry the first page's cid instead.
        const auto pages = data->find("pages");
        if (pages == data->end() || !pages->is_array() || pages->empty()) return false;
        if (!Integer(pages->front(), "cid", cid) || cid <= 0) return false;
    }
    meta.cid = std::to_string(cid);
    meta.title = Text(*data, "title", 512);
    const auto owner = data->find("owner");
    if (owner != data->end() && owner->is_object()) meta.author = Text(*owner, "name", 256);
    std::int64_t duration = 0;
    if (Integer(*data, "duration", duration) && duration > 0)
        meta.durationSec = static_cast<double>(duration);
    meta.cover = Text(*data, "pic", 2048);
    return true;
}

std::vector<VideoTrack> ParsePlayUrlTracks(const auth::Json& response) {
    std::vector<VideoTrack> out;
    const auto data = response.find("data");
    if (data == response.end() || !data->is_object()) return out;
    const auto dash = data->find("dash");
    if (dash == data->end() || !dash->is_object()) return out;
    const auto video = dash->find("video");
    if (video == dash->end() || !video->is_array()) return out;
    out.reserve(std::min<std::size_t>(video->size(), 32));
    for (const auto& entry : *video) {
        if (!entry.is_object()) continue;
        VideoTrack track;
        track.url = Either(entry, "baseUrl", "base_url");
        if (track.url.empty()) continue;
        const auto backups = entry.find("backupUrl");
        const auto legacy = entry.find("backup_url");
        const auto list = backups != entry.end() ? backups : legacy;
        if (list != entry.end() && list->is_array()) {
            for (const auto& item : *list) {
                if (item.is_string() && track.backupUrls.size() < 8)
                    track.backupUrls.push_back(item.get<std::string>());
            }
        }
        std::int64_t value = 0;
        if (Integer(entry, "id", value)) track.id = static_cast<int>(std::clamp<std::int64_t>(value, 0, 1000));
        if (Integer(entry, "codecid", value)) track.codecid = static_cast<int>(std::clamp<std::int64_t>(value, 0, 1000));
        if (Integer(entry, "width", value)) track.width = static_cast<int>(std::clamp<std::int64_t>(value, 0, 16384));
        if (Integer(entry, "height", value)) track.height = static_cast<int>(std::clamp<std::int64_t>(value, 0, 16384));
        out.push_back(std::move(track));
    }
    return out;
}

std::string SearchableTitle(std::string_view raw) {
    std::string text(raw);
    const auto trim = [](std::string& value) {
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
    };
    trim(text);
    if (text.empty()) return {};

    // "(Live)" / "（官方）": short bracketed asides only, matching {1,40}.
    std::string stripped;
    stripped.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const bool asciiOpen = text[i] == '(';
        const bool wideOpen = text.compare(i, 3, "\xEF\xBC\x88") == 0;  // （
        if (asciiOpen || wideOpen) {
            const auto close = text.find(')', asciiOpen ? i + 1 : std::string::npos);
            const auto wide = text.find("\xEF\xBC\x89", i + 3);  // ）
            auto end = close;
            std::size_t width = 1;
            if (wide != std::string::npos && (end == std::string::npos || wide < end)) { end = wide; width = 3; }
            const auto inner = end == std::string::npos ? 0 : end - (i + (asciiOpen ? 1 : 3));
            if (end != std::string::npos && inner <= 40) {
                stripped += ' ';
                i = end + width;
                continue;
            }
        }
        stripped += text[i++];
    }
    text = stripped;

    // Trailing edition markers: "- Remastered", "- Live", "中文版", ...
    static constexpr std::array<std::string_view, 12> Tails{
        "remastered", "remaster", "live", "acoustic", "inst", "off vocal",
        "伴奏", "纯音乐", "中文版", "日文版", "英文版", "国语版"};
    const auto lowerOf = [](std::string value) {
        for (auto& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        return value;
    };
    for (const auto& tail : Tails) {
        const auto needle = std::string(tail);
        auto haystack = lowerOf(text);
        auto at = haystack.rfind(needle);
        if (at == std::string::npos) continue;
        const auto after = at + needle.size();
        // Only when it ends the title, ignoring trailing spaces and dots.
        if (text.find_first_not_of(" .", after) != std::string::npos) continue;
        auto cut = at;
        while (cut > 0 && (text[cut - 1] == ' ' || text[cut - 1] == '-' || text[cut - 1] == ',')) --cut;
        text.resize(cut);
    }

    // "feat. X" and friends never help a search.
    for (const auto* marker : {" feat", " ft.", " ft ", " Feat", " FT"}) {
        const auto at = text.find(marker);
        if (at != std::string::npos) { text.resize(at); break; }
    }
    // Decorative tildes.
    std::string cleaned;
    cleaned.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 3, "\xE3\x80\x9C") == 0) { i += 2; continue; }  // 〜
        if (text.compare(i, 3, "\xEF\xBD\x9E") == 0) { i += 2; continue; }  // ～
        if (text[i] == '~') continue;
        cleaned += text[i];
    }
    text = cleaned;

    // Collapse spaces, then trim leading/trailing decoration.
    std::string collapsed;
    collapsed.reserve(text.size());
    bool pending = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t') { pending = !collapsed.empty(); continue; }
        if (pending) { collapsed += ' '; pending = false; }
        collapsed += c;
    }
    const auto decoration = [](std::string_view value, std::size_t at) {
        const auto c = static_cast<unsigned char>(value[at]);
        if (c == '-' || c == ' ' || c == '.' || c == ',') return 1;
        if (value.compare(at, 3, "\xC2\xB7") == 0) return 3;  // ·
        if (value.compare(at, 3, "\xE3\x80\x81") == 0) return 3;  // 、
        if (value.compare(at, 3, "\xE2\x80\x94") == 0) return 3;  // —
        if (value.compare(at, 3, "\xE2\x80\x93") == 0) return 3;  // –
        return 0;
    };
    // Trim decoration from both ends. Each pass must consume at least one byte,
    // otherwise it stops: a loop that cannot make progress is a hang.
    std::size_t begin = 0, end = collapsed.size();
    while (begin < end) {
        const auto width = static_cast<std::size_t>(decoration(collapsed, begin));
        if (!width || begin + width > end) break;
        begin += width;
    }
    while (end > begin) {
        auto consumed = 0u;
        for (const auto width : {3u, 1u}) {
            if (end - begin < width) continue;
            if (decoration(collapsed, end - width) == static_cast<int>(width)) { consumed = width; break; }
        }
        if (!consumed) break;
        end -= consumed;
    }
    const auto result = collapsed.substr(begin, end - begin);
    // Falling back to the raw title beats returning nothing.
    return result.empty() ? std::string(raw) : result;
}

MvResult SearchMv(const Want& want, const MvOptions& options, const Cancelled& cancelled,
                  const Exchange& exchange, std::vector<Ranked>& ranked) {
    MvResult result;
    ranked.clear();
    const auto title = SearchableTitle(want.title);
    if (title.empty() && want.artist.empty()) {
        result.error = MvError::Empty;
        result.detail = "no-song-title";
        return result;
    }

    std::string imgKey, subKey;
    try {
        const auto nav = Get("/x/web-interface/nav", {}, kMaxViewResponse, "https://www.bilibili.com/",
                             cancelled, exchange);
        // A failed nav is not fatal: the search still works unsigned, it just
        // loses the wbi signature and gets a lower rate limit.
        std::int64_t code = -1;
        if (Integer(nav, "code", code) && code == 0) WbiKeysFromNav(nav, imgKey, subKey);
    } catch (const std::exception& error) {
        if (std::string(error.what()) == "cancelled") { result.error = MvError::Cancelled; return result; }
    }

    const auto keyword = want.artist.empty() ? title : title + " " + want.artist;
    std::vector<std::pair<std::string, std::string>> params{
        {"search_type", "video"},
        {"keyword", keyword},
        {"page", "1"},
        {"page_size", std::to_string(options.pageSize > 0 ? options.pageSize : 24)},
        {"order", "totalrank"},
    };

    std::vector<Candidate> items;
    try {
        // The cache is checked before anything goes on the wire: a repeat of the
        // same song must not cost a request at all.
        if (options.throttle) {
            if (const auto* cached = options.throttle->Cached(keyword)) {
                try {
                    items = ParseSearchResults(Json::parse(*cached));
                } catch (...) {
                    items.clear();
                }
                if (!items.empty()) {
                    ranked = RankCandidates(std::move(items), want);
                    if (ranked.empty()) {
                        result.error = MvError::Empty;
                        result.detail = "no-candidate";
                        return result;
                    }
                    result.ok = true;
                    return result;
                }
            }
        }

        std::string query;
        if (!imgKey.empty() && !subKey.empty()) {
            const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            query = WbiSign(params, WbiMixinKey(imgKey, subKey), now);
        } else {
            std::string plain;
            for (const auto& [name, value] : params) {
                if (!plain.empty()) plain += '&';
                plain += PercentEncode(name);
                plain += '=';
                plain += PercentEncode(value);
            }
            query = plain;
        }
        const auto payload = Get("/x/web-interface/wbi/search/type", query, kMaxSearchResponse,
                                 "https://search.bilibili.com/", cancelled, exchange);
        if (options.throttle) options.throttle->MarkSearched();
        CheckCode(payload);
        items = ParseSearchResults(payload);
        if (options.throttle) {
            if (items.empty()) options.throttle->NoteEmpty();
            else options.throttle->Store(keyword, payload.dump());
        }
    } catch (const std::exception& error) {
        const auto text = std::string(error.what());
        if (text == "cancelled") { result.error = MvError::Cancelled; return result; }
        // -1200 and -412 are rate limits; park before the next attempt.
        if (options.throttle && (text == "service--1200" || text == "service--412"))
            options.throttle->NoteRateLimited();
        result.error = text == "network" ? MvError::Network : MvError::Service;
        result.detail = "search-" + text;
        return result;
    }

    ranked = RankCandidates(std::move(items), want);
    if (ranked.empty()) {
        result.error = MvError::Empty;
        result.detail = "no-candidate";
        return result;
    }
    result.ok = true;
    return result;
}

namespace {

// Shared tail of the resolve flow: view -> playurl -> pick a track. Used by both
// the matcher-driven ResolveMv and the picker-driven ResolveBvid, which differ
// only in how they choose the bvid.
MvResult ResolveChosen(std::string_view bvid, const std::string& fallbackTitle,
                       const std::string& fallbackAuthor, const MvOptions& options,
                       const Cancelled& cancelled, const Exchange& exchange) {
    MvResult result;
    VideoMeta meta;
    try {
        const auto payload = Get("/x/web-interface/view", "bvid=" + PercentEncode(bvid),
                                 kMaxViewResponse, "https://www.bilibili.com/", cancelled, exchange,
                                 options.cookie);
        CheckCode(payload);
        if (!ParseVideoMeta(payload, meta)) {
            result.error = MvError::Service;
            result.detail = "view-no-cid";
            return result;
        }
    } catch (const std::exception& error) {
        const auto text = std::string(error.what());
        if (text == "cancelled") { result.error = MvError::Cancelled; return result; }
        result.error = text == "network" ? MvError::Network : MvError::Service;
        result.detail = "view-" + text;
        return result;
    }

    // Without a cookie Bilibili caps anonymous callers at 480P regardless of what
    // is asked for, so the request ceiling follows the sign-in state. Signed in,
    // ask for the top: some videos really are 4K/HDR, and the picker ranks what
    // actually comes back. A ceiling of 80 used to make those unreachable even
    // though the request already carried fourk=1.
    const bool signedIn = !options.cookie.empty();
    const auto maxQn = signedIn ? 127 : 32;
    const auto qn = options.qualityCap > 0 ? std::min(options.qualityCap, maxQn) : maxQn;
    std::vector<VideoTrack> tracks;
    try {
        // fnval=16 asks for DASH, the only shape that keeps picture and sound in
        // separate files. fourk=1 lets a signed-in account reach 4K.
        const auto query = "bvid=" + PercentEncode(bvid) + "&cid=" + PercentEncode(meta.cid) +
            "&fnval=16&fnver=0&fourk=1&qn=" + std::to_string(qn) + "&high_quality=1";
        const auto payload = Get("/x/player/playurl", query, kMaxPlayUrlResponse,
                                 "https://www.bilibili.com/", cancelled, exchange, options.cookie);
        CheckCode(payload);
        tracks = ParsePlayUrlTracks(payload);
    } catch (const std::exception& error) {
        const auto text = std::string(error.what());
        if (text == "cancelled") { result.error = MvError::Cancelled; return result; }
        result.error = text == "network" ? MvError::Network : MvError::Service;
        result.detail = "playurl-" + text;
        return result;
    }

    VideoTrack picked;
    if (!PickVideoTrack(tracks, qn, picked)) {
        result.error = MvError::Unsupported;
        result.detail = "playurl-no-video";
        return result;
    }

    result.ok = true;
    result.error = MvError::None;
    result.detail.clear();
    result.value.bvid = std::string(bvid);
    result.value.cid = meta.cid;
    result.value.title = meta.title.empty() ? fallbackTitle : meta.title;
    result.value.author = meta.author.empty() ? fallbackAuthor : meta.author;
    result.value.durationSec = meta.durationSec;
    result.value.track = std::move(picked);
    return result;
}

}  // namespace

MvResult ResolveMv(const Want& want, const MvOptions& options, const Cancelled& cancelled,
                   const Exchange& exchange) {
    std::vector<Ranked> ranked;
    auto result = SearchMv(want, options, cancelled, exchange, ranked);
    if (!result.ok) return result;
    const auto& best = ranked.front().candidate;
    return ResolveChosen(best.bvid, best.title, best.author, options, cancelled, exchange);
}

MvResult ResolveBvid(std::string_view bvid, const MvOptions& options, const Cancelled& cancelled,
                     const Exchange& exchange) {
    MvResult result;
    // A bvid is "BV" plus 10 base58 characters. Checking it here keeps the page
    // from steering the request at an arbitrary path.
    if (bvid.size() != 12 || bvid.compare(0, 2, "BV") != 0) {
        result.error = MvError::Service;
        result.detail = "bvid-invalid";
        return result;
    }
    return ResolveChosen(bvid, {}, {}, options, cancelled, exchange);
}

namespace {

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

}  // namespace

HttpResponse SendBilibili(const HttpRequest& request, const Cancelled& cancelled) {
    HttpResponse response;
    // Two hosts only, both over https, no credentials in the URL: the API host for
    // lookups and the passport host for the QR sign-in flow.
    const std::string apiPrefix = std::string("https://") + kApiHost + "/";
    const std::string passportPrefix = std::string("https://") + kPassportHost + "/";
    const bool api = request.url.rfind(apiPrefix, 0) == 0;
    const bool passport = !api && request.url.rfind(passportPrefix, 0) == 0;
    if (request.url.size() > 4096 || (!api && !passport) ||
        request.url.find_first_of("\r\n #\\") != std::string::npos) return response;
    if (cancelled && cancelled()) return response;
    const auto& prefix = api ? apiPrefix : passportPrefix;

    Internet session{WinHttpOpen(L"LumeMv/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) return response;
    WinHttpSetTimeouts(session.value, 8000, 8000, 8000, 8000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    const auto host = Wide(api ? kApiHost : kPassportHost);
    Internet connection{WinHttpConnect(session.value, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) return response;

    const auto path = Wide(std::string_view(request.url).substr(prefix.size() - 1));
    Internet handle{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE)};
    if (!handle.value) return response;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(handle.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));

    std::wstring headers;
    for (const auto& [name, value] : request.headers) {
        if (name.empty() || value.empty() || name.size() > 64 || value.size() > 4096) return {};
        if (value.find_first_of("\r\n") != std::string::npos) return {};
        headers += Wide(name) + L": " + Wide(value) + L"\r\n";
    }
    if (!WinHttpSendRequest(handle.value, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
            headers.empty() ? 0 : static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(handle.value, nullptr)) return response;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return response;
    response.status = status;

    // The sign-in flow reads the session cookie from the response headers. Every
    // other call ignores this; nothing here is ever logged or echoed to a page.
    if (passport) {
        DWORD size2 = 0;
        WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                            WINHTTP_NO_OUTPUT_BUFFER, &size2, WINHTTP_NO_HEADER_INDEX);
        if (size2 > 0 && size2 <= 64 * 1024) {
            std::wstring raw(size2 / sizeof(wchar_t) + 1, L'\0');
            if (WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                                    WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &size2,
                                    WINHTTP_NO_HEADER_INDEX)) {
                raw.resize(wcsnlen(raw.c_str(), raw.size()));
                // Header lines are ASCII here (cookie values are percent/base64
                // encoded), so an explicit per-character narrowing is lossless and
                // avoids the wchar_t -> char warning MSVC treats as an error.
                std::string narrow;
                narrow.reserve(raw.size());
                for (const wchar_t c : raw) narrow.push_back(static_cast<char>(c & 0x7F));
                // Header names are case-insensitive; scan for the marker with a
                // local fold rather than depending on a helper from the anonymous
                // namespace above.
                constexpr std::string_view marker = "set-cookie:";
                std::string lowered(narrow);
                for (auto& c : lowered) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
                for (std::size_t at = 0; (at = lowered.find(marker, at)) != std::string::npos;) {
                    const auto start = at + marker.size();
                    auto end = lowered.find("\r\n", start);
                    if (end == std::string::npos) end = lowered.size();
                    auto valueStart = start;
                    while (valueStart < end && lowered[valueStart] == ' ') ++valueStart;
                    if (end > valueStart && response.cookies.size() < 16)
                        response.cookies.push_back(narrow.substr(valueStart, end - valueStart));
                    at = end;
                }
            }
        }
    }

    std::string body;
    while (body.size() < request.maxResponse) {
        if (cancelled && cancelled()) return {};
        DWORD got = 0;
        char buffer[8192];
        if (!WinHttpReadData(handle.value, buffer, sizeof(buffer), &got)) return {};
        if (!got) break;
        if (body.size() + got > request.maxResponse) return {};
        body.append(buffer, got);
    }
    response.body = std::move(body);
    return response;
}

}  // namespace lume::music::mv
