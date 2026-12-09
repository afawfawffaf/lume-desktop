#pragma once

// Protocol port of bili-mv-window 2.1.9 (index.cjs): normalize, parseDuration,
// scoreCandidate, rankCandidates and pickVideoTrack.
// The MIT License (MIT) Copyright (c) 2026 junxiang255
//
// Everything here is a pure function over already-fetched provider data: no IO,
// no clock, no global state. The network side lives in
// platform/windows/music_providers/bilibili_mv.cpp.

#include "core/music/music_provider_account.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lume::music::mv {

// What the current track looks like to the matcher.
struct Want {
    std::string title;
    std::string artist;
    // Milliseconds; zero means unknown and duration scoring is skipped.
    double durationMs = 0;
    bool ignoreCase = true;
};

// One search hit, already reduced to the fields the matcher reads.
struct Candidate {
    std::string bvid;
    std::string title;
    std::string author;
    std::string pic;
    // Raw "mm:ss" / "hh:mm:ss" text or a plain number, exactly as returned.
    std::string duration;
    std::uint64_t play = 0;
};

enum class ArtistSource { None, Title, Uploader, UploaderExact };

struct Score {
    double total = 0;
    double name = 0;
    double artist = 0;
    double other = 0;
    bool nameHit = false;
    bool artistHit = false;
    ArtistSource artistSource = ArtistSource::None;
};

// Removes bracketed asides, the usual marketing words and all punctuation, so
// "周杰伦 - 晴天【官方MV】" and "周杰伦晴天" compare equal. Returns empty when
// nothing survives; callers treat that as unmatchable.
std::string Normalize(std::string_view text, bool keepCase = false);

// Strips HTML tags and collapses whitespace. Search results carry <em> markers.
std::string StripTags(std::string_view text);

// "04:21" -> 261, "1:02:03" -> 3723, 261 -> 261. Zero on anything unparsable.
double ParseDuration(std::string_view text);

// Nullopt-like: returns false when the title normalizes to nothing.
bool ScoreCandidate(const Candidate&, const Want&, Score&);

struct Ranked {
    Candidate candidate;
    Score score;
};

// Highest total first. Ties keep their original search order (stable sort).
std::vector<Ranked> RankCandidates(std::vector<Candidate> items, const Want&);

// One DASH video track from playurl.
struct VideoTrack {
    // playurl's `baseUrl` (the JSON also spells it `base_url` in some versions).
    std::string url;
    // `backupUrl`/`backup_url`: other CDN hosts for the same track.
    std::vector<std::string> backupUrls;
    int id = 0;       // qn: 32/64/80/116/120...
    int codecid = 0;  // 7=AVC, 12=HEVC, 13=AV1
    int width = 0;
    int height = 0;
};

// Encoder compatibility first (AVC > AV1 > HEVC > other), then the highest id
// not above the cap. HEVC is last on purpose: WebView2 has no decoder for it and
// a picked HEVC track renders as a black frame. An empty result means the
// response carried no usable track.
bool PickVideoTrack(const std::vector<VideoTrack>&, int qnCap, VideoTrack&);

// Quality label -> qn cap. Unknown labels return 0.
int QualityToQn(std::string_view quality);

}  // namespace lume::music::mv
