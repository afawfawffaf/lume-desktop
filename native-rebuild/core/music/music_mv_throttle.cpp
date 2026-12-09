// Rate control for Bilibili search; see the header for why this exists.

#include "core/music/music_mv_throttle.h"

#include <algorithm>
#include <cctype>

namespace lume::music::mv {

SearchThrottle::SearchThrottle(ThrottlePolicy policy, Clock clock)
    : policy_(std::move(policy)), clock_(std::move(clock)) {
    if (!clock_) clock_ = [] { return std::int64_t{0}; };
    if (policy_.minGapMs < 0) policy_.minGapMs = 0;
    if (policy_.cacheTtlMs < 0) policy_.cacheTtlMs = 0;
    if (policy_.cooldownMs < 0) policy_.cooldownMs = 0;
    if (policy_.emptyStreakLimit < 1) policy_.emptyStreakLimit = 1;
    if (!policy_.cacheMax) policy_.cacheMax = 1;
}

std::string SearchThrottle::Key(std::string_view keyword) {
    // The original lowercases and trims; ASCII case folding is enough because
    // the rest of the key is already byte-exact.
    std::string out;
    out.reserve(keyword.size());
    for (const char c : keyword) out += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return out;
}

std::int64_t SearchThrottle::DelayBefore(std::string_view keyword) const {
    (void)keyword;
    const auto now = clock_();
    // A cooldown outranks the ordinary gap: it exists because the server already
    // said no, so waiting less than it would just earn another refusal.
    if (now < cooldownUntil_) return cooldownUntil_ - now;
    if (!searched_) return 0;
    const auto earliest = lastSearchAt_ + policy_.minGapMs;
    return earliest > now ? earliest - now : 0;
}

void SearchThrottle::MarkSearched() {
    lastSearchAt_ = clock_();
    searched_ = true;
}

const std::string* SearchThrottle::Cached(std::string_view keyword) {
    const auto key = Key(keyword);
    const auto found = cache_.find(key);
    if (found == cache_.end()) return nullptr;
    if (clock_() - found->second.at > policy_.cacheTtlMs) {
        cache_.erase(found);
        return nullptr;
    }
    return &found->second.body;
}

void SearchThrottle::Store(std::string_view keyword, std::string body) {
    if (body.empty()) return;
    const auto key = Key(keyword);
    if (key.empty()) return;
    cache_[key] = Entry{clock_(), std::move(body)};
    Prune();
}

void SearchThrottle::NoteEmpty() {
    if (++emptyStreak_ >= policy_.emptyStreakLimit) {
        cooldownUntil_ = clock_() + policy_.cooldownMs;
        emptyStreak_ = 0;
    }
}

bool SearchThrottle::Cooling() const { return clock_() < cooldownUntil_; }

void SearchThrottle::NoteRateLimited() {
    // A refusal is the strongest signal: park for the full cooldown.
    cooldownUntil_ = clock_() + policy_.cooldownMs;
    emptyStreak_ = 0;
}

void SearchThrottle::Prune() {
    const auto now = clock_();
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (now - it->second.at > policy_.cacheTtlMs) it = cache_.erase(it);
        else ++it;
    }
    // Still over budget: drop the oldest until it fits.
    while (cache_.size() > policy_.cacheMax) {
        auto oldest = cache_.begin();
        for (auto it = cache_.begin(); it != cache_.end(); ++it)
            if (it->second.at < oldest->second.at) oldest = it;
        cache_.erase(oldest);
    }
}

}  // namespace lume::music::mv
