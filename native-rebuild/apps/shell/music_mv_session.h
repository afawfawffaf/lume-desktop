#pragma once

// Owns the "background MV" feature: watches the current track, resolves a
// Bilibili MV for it off the UI thread, and publishes a playable loopback URL.
//
// Threading follows the rest of the shell: every public method belongs to the
// UI thread, the worker only touches its own state and signals through `wake`.
// Nothing here draws; the music page renders whatever State() reports.

#include "core/music/music_mv.h"
#include "core/music/music_mv_state.h"
#include "core/music/music_mv_throttle.h"
#include "core/music/music_types.h"
#include "platform/windows/music_providers/bilibili_cdn.h"
#include "platform/windows/music_providers/bilibili_mv.h"
#include "platform/windows/wallpaper/media_server.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::shell {

// The MV protocol lives under lume::music; alias it so the declarations stay short.
namespace mv = lume::music::mv;

using music::MusicMvChoice;
using music::MusicMvState;

struct MusicMvSessionOptions {
    // Worker completion posts to the shell message pump; never drain here.
    std::function<void()> wake;
    bool verification = false;
    // Injectable clock so throttle tests do not sleep.
    mv::Clock clock;
    // Injectable transport so tests never touch the network.
    mv::Exchange exchange;
    // Injectable reader factory. The default opens the real CDN; tests replace it
    // so the resolution flow can be exercised without any network at all.
    std::function<std::shared_ptr<mv::CdnReader>(const std::string& url, std::string& error)> openReader;
    // Injectable media server. Null keeps the default: the session creates its
    // own loopback server, which tests cannot bind to.
    std::function<platform::windows::WallpaperMediaServer*()> createServer;
    // 本 fork：手选 MV 的持久记录（按歌曲 id 记 bvid/搜索词）。空则不落盘。
    std::string pinsPath;
};

// The shell owns one of these; it is a pure controller with no window.
class MusicMvSession final {
public:
    explicit MusicMvSession(MusicMvSessionOptions);
    ~MusicMvSession();
    MusicMvSession(const MusicMvSession&) = delete;
    MusicMvSession& operator=(const MusicMvSession&) = delete;

    // Called whenever the shell's music snapshot changes. Cheap when the track
    // did not change: the common case is a position tick, which does nothing.
    void Update(const music::MusicSnapshot&);

    void SetEnabled(bool);
    bool Enabled() const;

    // Applies a user-chosen offset in seconds, clamped to +/-10s.
    void SetOffset(double seconds);
    double Offset() const;

    // "background" or "window"; anything else is ignored.
    void SetMode(const std::string&);
    std::string Mode() const;

    // Sign-in state feeding the resolve. The cookie raises the quality ceiling and
    // unlocks member-only videos; it is held here only for the duration of one
    // request and never appears in a state frame.
    void SetCredentials(std::string cookie, int qualityCap);
    // Quality ceiling actually requested: the account's own cap, or 480P without
    // a cookie.
    int QualityCap() const;

    // Independent background control.
    //
    // Pin() freezes whatever is showing: the current video keeps playing when the
    // track changes, and an empty queue no longer clears it. PinQuery() is the
    // same idea for a video that is not tied to any song, which is how the MV can
    // be a pure backdrop.
    void Pin();
    // Searches for `query` and pins the best match; empty unpins.
    // Returns false when the request was rejected (empty after trim, too long).
    bool PinQuery(std::string_view query);
    // Lists the top search hits instead of silently taking the best one. The page
    // renders them so the user picks. Returns false for the same reasons PinQuery
    // does; the result arrives asynchronously as MusicMvState::choices.
    bool SearchCandidates(std::string_view query);
    // Pins one candidate from the last SearchCandidates list, by bvid. Selecting
    // an unknown bvid is rejected rather than trusted, because the payload comes
    // from the page.
    bool PinCandidate(std::string_view bvid);
    // Drops the candidate list without touching what is currently showing.
    void ClearCandidates();
    void Unpin();
    bool Pinned() const;
    // 本 fork：清除当前歌曲记住的手选 MV，让它回到自动匹配优先。
    void ClearManual();

    // What the page renders. UI thread only.
    MusicMvState State() const;

    // Worker finished something; the shell calls this from its wake handler.
    // Returns true when the state changed and the page needs a new snapshot.
    bool Drain();

    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
