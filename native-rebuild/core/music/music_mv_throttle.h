#pragma once

// Rate control for Bilibili search.
//
// The API answers -1200/-412 when requests arrive too fast. The upstream mod
// learned this the hard way: its last commit throttles searches and caches per
// keyword after multi-round search "tripled request volume and tripped
// Bilibili's rate limit after a few songs". This is the same idea, but the clock
// is injected so the policy is testable without sleeping.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace lume::music::mv {

// Milliseconds since an arbitrary fixed epoch.
using Clock = std::function<std::int64_t()>;

struct ThrottlePolicy {
    // Minimum gap between two search requests, regardless of keyword.
    std::int64_t minGapMs = 700;
    // How long one keyword's results stay usable.
    std::int64_t cacheTtlMs = 5 * 60 * 1000;
    // Cache entries before the oldest is dropped.
    std::size_t cacheMax = 40;
    // Consecutive empty responses before the throttle parks itself.
    int emptyStreakLimit = 3;
    // How long it parks after hitting that limit.
    std::int64_t cooldownMs = 60 * 1000;
};

// Decides when a search may run and remembers recent results per keyword.
// Not thread-safe: the session owns one and calls it from its worker only.
class SearchThrottle final {
public:
    SearchThrottle(ThrottlePolicy policy, Clock clock);

    // Milliseconds the caller must wait before searching. Zero means "now".
    // Calling this does NOT reserve the slot; call MarkSearched after the request.
    std::int64_t DelayBefore(std::string_view keyword) const;

    // Records that a request was actually sent, starting the gap window.
    void MarkSearched();

    // Cached hit for this keyword, or nullptr. Expired entries are dropped.
    const std::string* Cached(std::string_view keyword);

    // Stores a successful result body for this keyword.
    void Store(std::string_view keyword, std::string body);

    // Records an empty result. After emptyStreakLimit in a row, the throttle
    // parks for cooldownMs and resets the streak.
    void NoteEmpty();

    // True while parked after repeated empties.
    bool Cooling() const;

    // Records a -1200/-412 so the next call waits the full cooldown.
    void NoteRateLimited();

    std::size_t CacheSize() const noexcept { return cache_.size(); }

private:
    static std::string Key(std::string_view keyword);
    void Prune();

    struct Entry {
        std::int64_t at = 0;
        std::string body;
    };

    ThrottlePolicy policy_;
    Clock clock_;
    std::int64_t lastSearchAt_ = 0;
    bool searched_ = false;
    int emptyStreak_ = 0;
    std::int64_t cooldownUntil_ = 0;
    std::unordered_map<std::string, Entry> cache_;
};

}  // namespace lume::music::mv
