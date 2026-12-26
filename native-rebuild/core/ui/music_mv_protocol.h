#pragma once

// Wire format for the MV layer. Kept beside the other page protocols so the page
// has one place to look for the shape of every message it receives.

#include "apps/shell/music_mv_session.h"

#include <string>
#include <string_view>

namespace lume::ui {

// Builds the `music-mv-state` frame. `url` is a loopback lease; it is never a
// CDN URL, so it is safe to hand to the page.
std::wstring EncodeMusicMvState(const shell::MusicMvState&);

// Parses a `music-mv` command from the page. Returns false for anything that is
// not exactly one of the known actions with a valid value.
struct MusicMvCommand {
    bool setEnabled = false;
    bool enabled = false;
    std::string mode;
    // Independent-background control: pin, unpin, or pin by search text.
    bool pin = false;
    bool unpin = false;
    bool clearManual = false;
    bool pinQuery = false;
    std::string query;
    // Detach the picture into its own always-on-top window, or bring it back.
    bool floatOn = false;
    bool floatOff = false;
    // Picker: list the hits for `query`, then pin the chosen bvid.
    bool searchCandidates = false;
    bool pinCandidate = false;
    bool clearCandidates = false;
    // Picture/audio alignment. Seconds, positive means the video runs ahead.
    bool setOffset = false;
    double offset = 0;
};
bool ParseMusicMvCommand(std::wstring_view, MusicMvCommand&);

// Commands from the floating MV window. It is a separate document with its own
// small vocabulary, so it gets its own frame type rather than sharing the card's
// parser: `drag` and `size` mean nothing to a card.
struct MusicMvWindowCommand {
    bool drag = false;
    bool close = false;
    bool size = false;
    bool pin = false;
    bool pinned = true;
    bool ready = false;
};
bool ParseMusicMvWindowCommand(std::wstring_view, MusicMvWindowCommand&);

}  // namespace lume::ui
