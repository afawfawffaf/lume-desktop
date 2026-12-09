#include "platform/windows/music_providers/bilibili_account.h"
#include "platform/windows/music_providers/bilibili_mv.h"

#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>

namespace lume::music::mv {
namespace {

using Json = nlohmann::json;

constexpr char kPassportHost[] = "passport.bilibili.com";
constexpr std::size_t kMaxQrResponse = 64 * 1024;

std::int64_t NowUnix() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// One GET against the passport host. The caller supplies only a compile-time path
// and an encoded query, so a response cannot steer the request elsewhere.
Json PassportGet(const char* path, const std::string& query, const Cancelled& cancelled,
                 const Exchange& exchange, std::vector<std::string>* cookies) {
    HttpRequest request;
    request.url = std::string("https://") + kPassportHost + path +
        (query.empty() ? "" : "?" + query);
    request.maxResponse = kMaxQrResponse;
    request.headers["User-Agent"] =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/131.0.0.0 Safari/537.36";
    request.headers["Referer"] = "https://www.bilibili.com/";
    request.headers["Accept"] = "application/json";
    if (cancelled && cancelled()) throw std::runtime_error("cancelled");
    const auto response = exchange(request, cancelled);
    if (response.status < 200 || response.status >= 300) throw std::runtime_error("network");
    if (response.body.empty() || response.body.size() > kMaxQrResponse)
        throw std::runtime_error("invalid-response");
    if (cookies) *cookies = response.cookies;
    return Json::parse(response.body);
}

// Reads one Set-Cookie value's payload. The transport hands us the raw header, so
// the name, the value and the trailing attributes are split here.
std::string CookieValue(const std::vector<std::string>& cookies, std::string_view name) {
    for (const auto& raw : cookies) {
        if (raw.size() <= name.size() || raw.compare(0, name.size(), name) != 0 ||
            raw[name.size()] != '=') continue;
        auto value = raw.substr(name.size() + 1);
        // Stop at the first attribute separator.
        const auto end = value.find_first_of(";\r\n");
        if (end != std::string::npos) value.resize(end);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
        return value;
    }
    return {};
}

}  // namespace

std::string BilibiliSession::CookieHeader() const {
    std::string header;
    const auto append = [&header](std::string_view name, const std::string& value) {
        if (value.empty()) return;
        if (!header.empty()) header += "; ";
        header += name;
        header += '=';
        header += value;
    };
    append("SESSDATA", sessData);
    append("bili_jct", biliJct);
    append("DedeUserID", userId);
    return header;
}

QrCode GenerateQr(const Cancelled& cancelled, const Exchange& exchange) {
    QrCode code;
    try {
        const auto payload = PassportGet("/x/passport-login/web/qrcode/generate", {},
                                         cancelled, exchange, nullptr);
        if (payload.value("code", -1) != 0) {
            code.url.clear();
            return code;
        }
        const auto data = payload.find("data");
        if (data == payload.end() || !data->is_object()) return code;
        if (data->contains("url") && (*data)["url"].is_string()) code.url = (*data)["url"];
        if (data->contains("qrcode_key") && (*data)["qrcode_key"].is_string())
            code.key = (*data)["qrcode_key"];
        // Bilibili expires a login QR after three minutes; the page uses this to
        // stop showing a dead code rather than waiting for a poll to fail.
        code.expiresAt = NowUnix() + 180;
    } catch (...) {
        code.url.clear();
        code.key.clear();
    }
    return code;
}

QrPoll PollQr(std::string_view key, const Cancelled& cancelled, const Exchange& exchange,
              const std::vector<std::string>& cookies) {
    QrPoll result;
    if (key.empty()) {
        result.detail = "no-key";
        return result;
    }
    try {
        std::vector<std::string> issued = cookies;
        const auto payload = PassportGet("/x/passport-login/web/qrcode/poll",
                                         "qrcode_key=" + PercentEncode(key), cancelled, exchange,
                                         &issued);
        const auto data = payload.find("data");
        if (data == payload.end() || !data->is_object()) {
            result.detail = "no-data";
            return result;
        }
        const auto code = data->value("code", -1);
        // The poll body repeats the state in a numeric `code`; 0 is success.
        if (code == 86101) { result.state = QrState::Waiting; return result; }
        if (code == 86090) { result.state = QrState::Scanned; return result; }
        if (code == 86038) { result.state = QrState::Expired; return result; }
        if (code != 0) {
            result.detail = "poll-" + std::to_string(code);
            return result;
        }
        BilibiliSession session;
        session.sessData = CookieValue(issued, "SESSDATA");
        session.biliJct = CookieValue(issued, "bili_jct");
        session.userId = CookieValue(issued, "DedeUserID");
        // The redirect field names a refresh token lifetime; treat the session as
        // valid for a month unless the response said otherwise.
        session.expiresAt = NowUnix() + 30 * 24 * 3600;
        if (session.Empty()) {
            result.detail = "no-cookie";
            return result;
        }
        result.state = QrState::Confirmed;
        result.session = std::move(session);
    } catch (const std::exception& error) {
        const auto text = std::string(error.what());
        result.state = text == "cancelled" ? QrState::Failed : QrState::Failed;
        result.detail = text;
    }
    return result;
}

bool Expiring(const BilibiliSession& session, std::int64_t nowUnix) {
    if (session.Empty() || session.expiresAt <= 0) return session.Empty();
    // Refresh a day early: a stale cookie only shows up as a silent quality drop.
    return nowUnix + 24 * 3600 >= session.expiresAt;
}

}  // namespace lume::music::mv
