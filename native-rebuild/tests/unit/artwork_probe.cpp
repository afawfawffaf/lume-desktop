// 诊断：本地曲库的封面为什么读不出来。
//
// 直接调用 MusicLibrarySession::Artwork，报告它到底返回了什么，
// 而不是靠猜哪一层把封面清空了。
#include "vendor/nlohmann/json.hpp"
#include "apps/shell/music_library_session.h"
#include "core/music/music_library.h"

#include <filesystem>
#include <iostream>
#include <string>

using namespace lume;
using Json = nlohmann::json;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cout << "usage: artwork-probe <music-library-root>\n";
        return 2;
    }
    const std::filesystem::path root = std::filesystem::u8path(argv[1]);
    std::cout << "root: " << root.u8string() << '\n';

    shell::MusicLibrarySessionOptions options;
    options.root = root;
    shell::MusicLibrarySession session(options);

    const bool restored = session.Restore();
    std::cout << "Restore: " << (restored ? "ok" : "failed")
              << "  error=" << session.LastError() << '\n';

    // 状态是宽字符串，转成 UTF-8 再解析。
    const auto wide = session.State(0, 10, {});
    std::string utf8;
    utf8.reserve(wide.size());
    for (const auto ch : wide) utf8.push_back(ch < 128 ? static_cast<char>(ch) : '?');

    std::size_t total = 0;
    Json tracks = Json::array();
    try {
        const auto data = Json::parse(utf8);
        total = data.value("total", 0ULL);
        if (data.contains("tracks")) tracks = data["tracks"];
    } catch (const std::exception& error) {
        std::cout << "State parse failed: " << error.what() << "\n";
        std::cout << "raw: " << utf8.substr(0, 300) << '\n';
        return 1;
    }
    std::cout << "total tracks: " << total << "  page returned: " << tracks.size() << "\n\n";

    int ok = 0, fail = 0;
    for (const auto& track : tracks) {
        const auto id = track.value("id", std::string{});
        if (id.empty()) continue;
        const auto png = session.Artwork(id);
        if (png && !png->empty()) {
            ++ok;
            std::cout << "  OK   " << track.value("title", std::string{})
                      << "  png=" << png->size() << "B\n";
        } else {
            ++fail;
            std::cout << "  FAIL " << track.value("title", std::string{})
                      << "  id=" << id << '\n';
            std::cout << "        token   = " << track.value("artwork", std::string{}) << '\n';
            std::cout << "        avail   = " << track.value("available", false) << '\n';
            std::cout << "        error   = " << track.value("error", std::string{}) << '\n';
        }
    }
    std::cout << "\nartwork ok=" << ok << " fail=" << fail << '\n';
    return 0;
}
