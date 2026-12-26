#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace lume::ui {
struct MusicLibraryCommand {
    std::string action;
    std::string id;
    std::size_t offset = 0;
    std::size_t limit = 100;
    // 本 fork：大小写不敏感的子串，由本机在整库上匹配，而不只是当前这一页。
    std::string query;
    // User-configured LX audio resolver URL template. It stays on the local
    // machine and is persisted beside lxsync.py.
    std::string resolver;
    bool visible = false;
    std::string quality = "auto";
    bool checkLibrary = true;
};

std::optional<MusicLibraryCommand> ParseMusicLibraryCommand(std::wstring_view) noexcept;
} // namespace lume::ui
