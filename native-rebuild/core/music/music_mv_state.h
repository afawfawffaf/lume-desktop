#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lume::music {

// One search hit shown to the user so they can pick the video themselves instead
// of trusting the matcher. Only fields the picker renders are kept.
struct MusicMvChoice {
    std::string bvid;
    std::string title;
    std::string author;
    // Cover image URL from Bilibili's own CDN. The page never loads it directly:
    // the media server proxies it so the renderer's CSP and the user's network
    // identity stay under our control.
    std::string cover;
    std::uint64_t plays = 0;
    // Duration in seconds, zero when the response did not say.
    double duration = 0;
};

// What the page needs to render the MV layer.
struct MusicMvState {
    // Off means no MV is shown and no work is scheduled.
    bool enabled = false;
    // A track is playing and an MV is wanted for it.
    bool active = false;
    // Loopback URL the <video> element can load, empty until resolved.
    std::string url;
    std::string bvid;
    std::string title;
    std::string author;
    int width = 0;
    int height = 0;
    // Seconds of audio/video offset the page should apply.
    double offset = 0;
    // "background" fills the card behind the lyrics; "window" floats above them.
    std::string mode = "background";
    // "idle", "searching", "ready", "failed", "cooling".
    std::string status = "idle";
    // Bounded, page-safe detail: never a URL, cookie or token.
    std::string detail;
    // Independent background: the current video stays put across track changes
    // and plays even with nothing queued. This is the mode the user asked for;
    // without it the MV is a companion to whatever song is playing.
    bool pinsCurrent = false;
    // What the pin is anchored to, for the UI: "track" or "query".
    std::string pinKind;
    // The search text behind a manual pin, so the page can show what is locked.
    std::string pinQuery;
    // 本 fork：当前歌曲是否记住了一个手动搜索的 MV。
    bool manualMv = false;
    // Candidates for the picker. Filled by SearchCandidates and cleared once the
    // user chooses or cancels; empty whenever there is nothing to choose from.
    std::vector<MusicMvChoice> choices;
    // Bumped on every fresh candidate list so the page can tell a repaint from a
    // new search that happens to return the same videos.
    std::uint64_t choicesRevision = 0;
    // True while the detached always-on-top window is showing this MV. The shell
    // owns that window, so this is a shell-level flag the pages only mirror.
    bool floating = false;
    // Transport state, stamped on by the shell when it encodes the frame. The
    // floating window receives no other message, so it would never learn that the
    // song paused without these.
    bool playing = false;
    double position = 0;
};

}  // namespace lume::music
