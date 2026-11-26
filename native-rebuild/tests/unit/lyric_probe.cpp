// 本地歌词读取诊断：直接调 LoadLocalLyrics，看它到底返回什么。
#include "platform/windows/music_local_lyrics.h"
#include "core/music/music_model.h"

#include <filesystem>
#include <iostream>
#include <string>

using namespace lume;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cout << "usage: lyric-probe <music-dir>\n";
        return 2;
    }
    const std::filesystem::path dir = std::filesystem::u8path(argv[1]);
    int ok = 0, fail = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != L".mp3" && entry.path().extension() != L".flac") continue;
        music::Track track;
        // id 必须是 local- 前缀，否则会直接返回 not-local
        track.id = "local-1";
        track.title = entry.path().stem().u8string();
        track.source = entry.path().u8string();
        track.duration = 200;
        const auto result = music::LoadLocalLyrics(track, {});
        if (!result.error.empty()) {
            ++fail;
            if (fail <= 3)
                std::cout << "FAIL " << entry.path().filename().u8string()
                          << "  error=" << result.error << "\n";
        } else if (result.lines.empty()) {
            ++fail;
            if (fail <= 3)
                std::cout << "EMPTY " << entry.path().filename().u8string() << "\n";
        } else {
            ++ok;
            if (ok <= 3)
                std::cout << "OK   " << entry.path().filename().u8string()
                          << "  lines=" << result.lines.size() << "\n";
        }
    }
    std::cout << "\nok=" << ok << " fail=" << fail << '\n';
    return 0;
}
