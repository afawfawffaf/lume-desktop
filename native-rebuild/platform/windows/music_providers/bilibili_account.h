#pragma once
#include "core/music/music_provider_account.h"
#include "platform/windows/music_providers/bilibili_mv.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Bilibili QR sign-in, kept separate from the music provider accounts.
//
// The music providers (`netease`/`qq`/`kugou`) are catalog accounts: their enum
// feeds a page that asserts exactly three platforms, and adding a fourth would
// ripple through that contract. Bilibili is not a catalog here -- it only raises
// the quality ceiling for an MV -- so it gets its own small channel and its own
// credential file.
namespace lume::music::mv {

// Reuse this module's own transport types, not the provider ones: the sign-in
// calls go through the same exchange the resolve flow uses.
using Cancelled = auth::Cancelled;

// The cookie header a signed-in session sends. Only these three survive: they are
// what Bilibili needs to recognise the account, and nothing else is kept.
struct BilibiliSession {
    std::string sessData;  // SESSDATA: the actual session token
    std::string biliJct;   // bili_jct: CSRF token, sent on write APIs
    std::string userId;    // DedeUserID: numeric account id
    std::int64_t expiresAt = 0;  // unix seconds; 0 means unknown

    bool Empty() const { return sessData.empty() || userId.empty(); }
    // "SESSDATA=...; bili_jct=...; DedeUserID=..." for the Cookie header.
    std::string CookieHeader() const;
};

struct QrCode {
    // The URL the QR encodes; the page renders it as a QR image.
    std::string url;
    // Opaque key the poll call quotes back.
    std::string key;
    std::int64_t expiresAt = 0;
};

// Passport status values Bilibili documents for the poll endpoint.
enum class QrState {
    // 86101: not scanned yet.
    Waiting,
    // 86090: scanned on the phone, waiting for the user to confirm.
    Scanned,
    // 0: confirmed and the cookie has been issued.
    Confirmed,
    // 86038: the code expired and a new one is needed.
    Expired,
    // Anything else, including network failures.
    Failed,
};

struct QrPoll {
    QrState state = QrState::Failed;
    // Filled only when state == Confirmed.
    BilibiliSession session;
    // Provider detail, never shown raw to the user.
    std::string detail;
};

// Both calls go through `exchange`, so tests exercise the state machine without
// touching the network. Neither throws.
QrCode GenerateQr(const Cancelled&, const Exchange&);
// Polls one code. On success it parses Set-Cookie into a session.
QrPoll PollQr(std::string_view key, const Cancelled&, const Exchange&, const std::vector<std::string>& cookies = {});

// Whether a stored session is close enough to expiry to refresh proactively.
bool Expiring(const BilibiliSession&, std::int64_t nowUnix);

}  // namespace lume::music::mv
