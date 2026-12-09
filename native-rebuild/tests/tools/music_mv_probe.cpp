// Local probe for the Bilibili MV port. Not shipped and not a test.
//
// Runs the production protocol code against the real API for a handful of songs
// and prints, per song, the ranked candidates and the resolved video-only track.
// It downloads nothing: the point is to show that search, ranking and playurl
// resolution work end to end.
//
// Usage: lume-music-mv-probe [song ...]
// Default songs exercise CJK, Latin and a deliberately hard case.

#include "platform/windows/music_providers/bilibili_mv.h"
#include "core/music/music_mv.h"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

namespace {

using lume::music::mv::MvError;
using lume::music::mv::MvOptions;
using lume::music::mv::ResolveMv;
using lume::music::mv::SendBilibili;
using lume::music::mv::Want;

const char* ErrorName(MvError error) {
    switch (error) {
    case MvError::None: return "none";
    case MvError::Network: return "network";
    case MvError::Service: return "service";
    case MvError::Empty: return "empty";
    case MvError::Unsupported: return "unsupported";
    case MvError::Cancelled: return "cancelled";
    }
    return "?";
}

const char* CodecName(int codecid) {
    switch (codecid) {
    case 7: return "AVC/H.264";
    case 12: return "HEVC/H.265";
    case 13: return "AV1";
    default: return "other";
    }
}

std::string QualityName(int qn) {
    if (qn >= 120) return "4K";
    if (qn >= 116) return "1080P60";
    if (qn >= 80) return "1080P";
    if (qn >= 64) return "720P";
    if (qn >= 32) return "480P";
    return "?" + std::to_string(qn);
}

struct Song {
    const char* title;
    const char* artist;
    double durationMs;
};

}  // namespace

int main(int argc, char** argv) {
    std::vector<Song> songs;
    if (argc > 1) {
        for (int i = 1; i < argc; ++i) songs.push_back({argv[i], "", 0});
    } else {
        songs = {
            {"晴天", "周杰伦", 269000},
            {"Hello", "Adele", 367000},
            {"夜に駆ける", "YOASOBI", 261000},
            {"Bohemian Rhapsody", "Queen", 355000},
        };
    }

    std::cout << "bilibili MV probe (anonymous, 480P ceiling)\n";
    for (const auto& song : songs) {
        std::cout << "\n=== " << song.title;
        if (*song.artist) std::cout << " - " << song.artist;
        std::cout << " ===\n";

        Want want;
        want.title = song.title;
        want.artist = song.artist;
        want.durationMs = song.durationMs;

        MvOptions options;
        const auto started = std::chrono::steady_clock::now();
        const auto result = ResolveMv(want, options, {}, SendBilibili);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();

        if (!result.ok) {
            std::cout << "  FAILED  error=" << ErrorName(result.error)
                      << " detail=" << result.detail << " (" << elapsed << " ms)\n";
            continue;
        }
        std::cout << "  bvid    " << result.value.bvid << '\n';
        std::cout << "  title   " << result.value.title << '\n';
        std::cout << "  author  " << result.value.author << '\n';
        std::cout << "  cid     " << result.value.cid << '\n';
        std::cout << "  track   " << CodecName(result.value.track.codecid)
                  << " " << result.value.track.width << "x" << result.value.track.height
                  << " (" << QualityName(result.value.track.id) << ")\n";
        // Only the origin is printed: the full URL is a signed CDN link.
        const auto& url = result.value.track.url;
        const auto slash = url.find('/', url.find("//") + 2);
        std::cout << "  cdn     " << (slash == std::string::npos ? url : url.substr(0, slash))
                  << " (signed, expires in ~2h)\n";
        std::cout << "  backups " << result.value.track.backupUrls.size() << '\n';
        std::cout << "  elapsed " << elapsed << " ms\n";
    }
    return 0;
}
