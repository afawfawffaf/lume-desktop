#pragma once
#include "platform/windows/wallpaper/media_server.h"
#include <atomic>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace lume::platform::windows::wallpaper {
// References only. These files are owned by Steam and must never enter the
// library's copy, save or removal paths.
struct WorkshopProject {
    std::filesystem::path folder, file, cover;
    std::string title, thumbnail;
    std::string type; // "video", "scene" or "web"
    std::uint64_t bytes = 0;
    bool Video() const { return type == "video"; }
    bool Available() const;
    WallpaperMediaSource Source(bool poster) const;
};
struct WorkshopIndex {
    std::map<std::string, WorkshopProject> projects;
    std::size_t skipped = 0;
};
std::vector<std::filesystem::path> SteamWorkshopRoots(const std::filesystem::path& steam = {});
WorkshopIndex ScanWorkshop(const std::vector<std::filesystem::path>& roots, const std::atomic<bool>& stop);
// Only request playback of an individual project. Playlist storage belongs to Lume.
bool OpenInWallpaperEngine(const WorkshopProject& project, std::string& error);
}
