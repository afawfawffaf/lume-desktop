#include "apps/shell/external_lyrics.h"
#include "platform/windows/music_online_provider.h"
#include "platform/windows/text_util.h"
#include "core/music/music_online_lyrics.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <map>
#include <mutex>
#include <optional>

namespace lume::shell {

std::wstring LyricLineAt(const std::vector<music::LyricLine>& lines, double position) {
    const music::LyricLine* current = nullptr;
    for (const auto& line : lines) { if (line.startTime > position + .15) break; current = &line; }
    if (!current) return {};
    const auto end = current->endTime > current->startTime ? current->endTime : current->startTime + 8;
    if (position > end + 3) return {};
    return text::Wide(current->fullText);
}

dynamic_island::LyricCues LyricCuesOf(const std::vector<music::LyricLine>& lines) {
    if (lines.empty()) return nullptr;
    auto cues = std::make_shared<std::vector<dynamic_island::LyricCue>>();
    cues->reserve(lines.size());
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const double next = i + 1 < lines.size() ? lines[i + 1].startTime : line.startTime + 8;
        cues->push_back({line.startTime, line.endTime > line.startTime ? line.endTime : next, text::Wide(line.fullText)});
    }
    return cues;
}

namespace {
using music::auth::Json;
using music::auth::Provider;

// Ignore typography, but keep version remarks: live, accompaniment and studio
// recordings have different timing even when the song and singer are the same.
std::wstring Normal(std::wstring_view value) {
    std::wstring result;
    for (const wchar_t c : value) {
        if (std::iswspace(c) || std::iswpunct(c) || c == L'·' || c == L'・' || c == L'、' ||
            c == L'（' || c == L'）' || c == L'【' || c == L'】' || c == L'《' || c == L'》') continue;
        result.push_back(static_cast<wchar_t>(std::towlower(c)));
    }
    return result;
}
std::vector<std::wstring> Artists(std::wstring_view value) {
    std::vector<std::wstring> result;
    std::wstring part;
    std::wstring all(value);
    all.push_back(L'/');
    for (const wchar_t c : all) {
        if (c == L'/' || c == L',' || c == L'，' || c == L'、' || c == L'&' || c == L';') {
            if (auto n = Normal(part); !n.empty()) result.push_back(std::move(n));
            part.clear();
        } else part.push_back(c);
    }
    return result;
}

struct Request { std::string key; std::wstring title, artist; double duration = 0; std::uint64_t generation = 0; };

// Require the recording's title and a named artist. Do not fall back to a
// different singer when the requested recording is absent from a catalogue.
struct Candidate { Provider provider = Provider::Netease; std::string id; double length = 0, score = 0; };
std::optional<Candidate> Match(const Json& page, const Request& request) {
    if (!page.is_object() || !page.contains("tracks") || !page["tracks"].is_array()) return {};
    const auto title = Normal(request.title);
    const auto artists = Artists(request.artist);
    std::optional<Candidate> best;
    for (const auto& item : page["tracks"]) {
        if (!item.is_object() || !item.contains("id") || !item["id"].is_string() || !item.contains("title") ||
            !item["title"].is_string()) continue;
        const auto raw = text::Wide(item["title"].get<std::string>());
        if (title.empty() || Normal(raw) != title) continue;
        double score = 0;
        if (!artists.empty()) {
            const auto candidate = Artists(text::Wide(item.value("artist", std::string{})));
            bool shared = false;
            for (const auto& x : artists) for (const auto& y : candidate)
                if (x == y || (x == L"jay" && y == L"周杰伦") || (y == L"jay" && x == L"周杰伦")) shared = true;
            if (!shared) continue;
        }
        if (raw.find_first_of(L"(（[【") != raw.npos && request.title.find_first_of(L"(（[【") == std::wstring::npos) score += 20;
        const double length = item.value("duration", 0.0);
        if (request.duration > 1 && length > 1) {
            const double gap = std::abs(length - request.duration);
            if (gap > 8) continue;
            score += gap;
        }
        if (!best || score < best->score) best = Candidate{{}, item["id"].get<std::string>(), length, score};
    }
    return best;
}
}  // namespace

struct ExternalLyrics::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    std::atomic<bool> stop{false};
    bool done = false;
    std::optional<Request> pending;
    std::atomic<std::uint64_t> generation{0};
    // Results by track, oldest first out. A network failure retries after a minute.
    struct Entry { dynamic_island::LyricCues cues; bool failed = false; ULONGLONG at = 0; };
    std::map<std::string, Entry> cache;
    std::deque<std::string> order;

    // UI-thread state: the current track. Position belongs to the player when it
    // publishes one; the fallback clock below covers the case where it does not.
    std::string key;
    bool requested = false;
    // 本 fork：外部播放器的兜底时钟。
    //
    // 网易云、QQ 音乐这类播放器经常不通过系统接口给出进度，页面读窗口也
    // 可能失败（播放器改版、结构变化）。旧版在这种情况下用自己累加的时钟
    // 驱动歌词；新版把这条路去掉了，于是 positionKnown 一直是 false，
    // Apply 开头直接 Clear()，歌词根本不出来。
    //
    // 旧版本恢复这条时钟时用了「是否切过歌」作为启用条件，于是 Lume 启动时
    // 已经在播的那首歌永远拿不到歌词：它没有可信位置，又不允许兜底。这里改成
    // 按「这首曲目当前有没有可信位置」判断：没有就由时钟驱动，一旦播放器
    // 开始给出位置，立刻交还控制权，绝不覆盖可信读数。
    bool timed = false;          // 这首曲目当前是否由兜底时钟计时
    double clock = 0;            // 秒
    ULONGLONG clockAt = 0;
    bool playing = false;

    std::vector<music::LyricLine> Find(const Request& request) {
        const auto cancelled = [this, g = request.generation] { return stop || generation.load() != g; };
        const auto query = text::Utf8(request.artist.empty() ? request.title : request.title + L" " + request.artist);
        if (query.empty()) return {};
        // Another catalogue may have the exact recording when the first one
        // only lists covers. Never use a cover as an approximate lyric match.
        std::vector<Candidate> found;
        for (const auto provider : {Provider::Netease, Provider::Kugou, Provider::QQ}) {
            try {
                const auto page = music::online::Execute(provider, "search", {{"query", query}, {"limit", 10}}, nullptr, cancelled);
                auto match = Match(page, request);
                if (!match) continue;
                match->provider = provider;
                found.push_back(*match);
                if (match->score < 100) break;
            } catch (...) {
                if (cancelled()) throw;
            }
        }
        std::stable_sort(found.begin(), found.end(), [](const Candidate& x, const Candidate& y) { return x.score < y.score; });
        for (const auto& match : found) {
            try {
                const auto raw = music::online::Execute(match.provider, "lyrics", {{"id", match.id}}, nullptr, cancelled);
                auto result = music::ParseOnlineLyrics(match.provider, raw, match.length);
                if (result.error.empty() && !result.lines.empty() && music::ValidateLyrics(result.lines)) return std::move(result.lines);
            } catch (...) {
                if (cancelled()) throw;
            }
        }
        return {};
    }
    void Run() {
        for (;;) {
            Request request;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stop || pending; });
                if (stop) return;
                request = std::move(*pending);
                pending.reset();
            }
            Entry entry;
            try { entry.cues = LyricCuesOf(Find(request)); }
            catch (...) { entry.failed = true; }
            // A lookup cut short by a newer track is not a result.
            if (generation.load() != request.generation) { std::lock_guard lock(mutex); if (stop) return; continue; }
            entry.failed = entry.failed || !entry.cues;
            entry.at = GetTickCount64();
            std::lock_guard lock(mutex);
            if (stop) return;
            if (!cache.count(request.key)) {
                order.push_back(request.key);
                while (order.size() > 32) { cache.erase(order.front()); order.pop_front(); }
            }
            cache[request.key] = std::move(entry);
        }
    }
};

ExternalLyrics::ExternalLyrics() : impl_(std::make_shared<Impl>()) {
    worker_ = std::thread([state = impl_] {
        state->Run();
        std::lock_guard lock(state->mutex);
        state->done = true;
        state->wake.notify_all();
    });
}
ExternalLyrics::~ExternalLyrics() {
    std::unique_lock lock(impl_->mutex);
    impl_->stop = true;
    ++impl_->generation;
    impl_->wake.notify_all();
    // A lookup blocked on the network must not stall exit; the worker owns its state.
    const bool finished = impl_->wake.wait_for(lock, std::chrono::milliseconds(1500), [this] { return impl_->done; });
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}

void ExternalLyrics::Clear() {
    auto& s = *impl_;
    if (!s.key.empty()) ++s.generation;
    s.key.clear();
    s.requested = false;
    s.timed = false;
    s.clock = 0;
    std::lock_guard lock(s.mutex);
    s.pending.reset();
}

void ExternalLyrics::Apply(dynamic_island::Media& media) {
    auto& s = *impl_;
    const auto now = GetTickCount64();
    media.lyrics.reset();
    if (!media.available || media.title.empty()) { Clear(); return; }
    const auto key = media.app + "\n" + text::Utf8(media.title) + "\n" + text::Utf8(media.artist);
    if (key != s.key) {
        // A new track starts its clock at zero. It is not known yet whether the
        // player will publish a position for it, so the fallback clock is armed
        // for now and disarmed the moment a real reading arrives.
        s.timed = true;
        s.key = key;
        s.requested = false;
        s.clock = 0;
        s.clockAt = now;
        s.playing = media.playing;
    }
    // A trustworthy player position always wins over the fallback clock. Doing
    // this after the track check keeps a resumed track on the real reading.
    if (media.positionKnown) s.timed = false;
    if (s.playing) s.clock += static_cast<double>(now - s.clockAt) / 1000;
    s.clockAt = now;
    s.playing = media.playing;

    dynamic_island::LyricCues cues;
    {
        std::lock_guard lock(s.mutex);
        const auto found = s.cache.find(key);
        const bool retry = found != s.cache.end() && found->second.failed && now - found->second.at > 60000;
        if (found != s.cache.end() && !retry) cues = found->second.cues;
        else if (!s.requested || retry) {
            s.requested = true;
            if (retry) found->second.at = now;
            s.pending = Request{key, media.title, media.artist, media.duration, ++s.generation};
            s.wake.notify_all();
        }
    }
    if (!cues) return;
    // Only the fallback clock may move the reported position, and only while the
    // player has none of its own. A player that publishes a position keeps it,
    // even when it reports no total length: the caller must never see a made-up
    // reading in place of a real one.
    if (!media.positionKnown && s.timed) media.position = s.clock;
    else if (!media.positionKnown && !s.timed) return;
    media.lyrics = std::move(cues);
}

}  // namespace lume::shell
