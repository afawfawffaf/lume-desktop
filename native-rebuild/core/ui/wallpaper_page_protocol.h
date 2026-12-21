#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lume::ui {
enum class WallpaperAction {
    Snapshot, Refresh, Import, StopAll, Download, Cancel, Remove, Apply,
    Pause, Resume, Stop, Fit, Volume, PauseFullscreen, Preview, EndPreview, Like, ApplyAll, Stats, EndStats,
    RefreshVideos, ScanWorkshop, ScheduleAdd, ScheduleRemove, ScheduleEnabled,
    PlaylistAdd, PlaylistRemove, PlaylistMove, PlaylistClear, PlaylistDelay, PlaylistOrder, PlaylistEnabled,
    PlaylistInsert, PlaylistDuration, PlaylistPrevious, PlaylistNext, PlaylistNew, PlaylistConfig,
    PlaylistLoad, PlaylistSave, PlaylistSaved, PlaylistDelete
};
struct WallpaperPageCommand {
    WallpaperAction action = WallpaperAction::Snapshot;
    std::string id;
    std::string time;
    std::string order;
    std::string mode;
    std::string name;
    std::string keys;
    std::uint64_t display = 0;
    int volume = 0;
    int number = 0;
    int index = 0;
    bool flag = false;
};
bool ValidWallpaperTime(std::string_view time) noexcept;
bool ValidWallpaperId(std::string_view id) noexcept;
std::optional<WallpaperPageCommand> ParseWallpaperPageJson(std::wstring_view json) noexcept;
}
