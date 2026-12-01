#pragma once
#include "apps/shell/material_selection_request.h"

#include "core/dynamic_island/island_model.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include "apps/shell/island_reminder_scheduler.h"
#include "platform/windows/dynamic_island/island_window.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace lume::shell {
struct DynamicIslandSessionOptions {
    std::string preferencesPath;
    // UI-thread ports. The host validates media identity and queues playback work.
    std::function<void(const std::wstring&)> notify;
    std::function<void(dynamic_island::Action, const dynamic_island::Media&)> control;
    std::function<std::optional<dynamic_island::Media>()> externalMedia;
    std::function<void(dynamic_island::Action)> externalControl;
    std::function<void(bool playing)> externalSetPlaying;
    std::function<void()> openSettings;
    std::function<std::uint64_t()> monotonicMillis;
    // The calendar todo store shared with the calendar and today todo widgets.
    platform::windows::IslandTodoSource todos;
    // Current weather, read on demand from the weather component. The island
    // never fetches, locates or stores weather itself.
    std::function<dynamic_island::Weather()> weather;
    // UTC milliseconds of the provider snapshot, so stale cached readings do
    // not generate weather alerts. Zero means that freshness is unknown.
    std::function<std::uint64_t()> weatherUpdatedAt;
    // Optional deterministic context for isolated reminder verification.
    std::function<IslandReminderTick()> notificationContext;
    std::function<bool()> notificationAllowed;
    std::function<void()> openWeatherSettings;
    std::function<void()> openPerformanceSettings;
    std::function<void(bool)> weatherActive;
    // Bundled Forest sample background; independent of the user's desktop.
    std::function<std::wstring()> previewWallpaper;
    // Optional display inventory port; production reads the connected Windows monitors.
    std::function<std::vector<platform::windows::IslandMonitor>()> monitors;
    // 本 fork 新增：架子卡片的剪贴板数据。会话只读取宿主给的行，
    // 不碰剪贴板本身；点击某行时把 id 交回宿主去复制。
    std::function<std::vector<platform::windows::IslandShelfRow>()> shelfRows;
    std::function<void(std::uint64_t)> shelfCopy;
    // 清空剪贴板历史。
    std::function<void()> shelfClear;
    // 切换某条剪贴板记录的置顶状态。
    std::function<void(std::uint64_t)> shelfPin;
    // 删除某条剪贴板记录。
    std::function<void(std::uint64_t)> shelfRemove;
    // 本 fork：音乐卡上的音量与拖动进度。窗口只报需求，播放器由宿主驱动。
    std::function<void(double)> musicSeekTo;    // 秒
    std::function<void(double)> musicSetVolume; // 0..1
    // 音量与静音状态由宿主的播放器提供，岛的模型本身不持有这两项。
    std::function<double()> musicVolume;
    std::function<bool()> musicMuted;
    // 钉住：true 时整个岛不再自动收起。
    std::function<void(bool)> musicSetPinned;
    // 当前是否已钉住，供每帧重画时还原按钮状态。
    std::function<bool()> musicPinned;
    // Optional isolated voice ports. Production uses a dedicated WAV device;
    // verification can observe synchronized presentation without audible output.
    std::function<void(bool)> reminderVoice;
    std::function<float()> reminderVoiceLevel;
    std::function<std::optional<unsigned>()> reminderVoicePosition;
};

class DynamicIslandSession final {
public:
    DynamicIslandSession(HINSTANCE, DynamicIslandSessionOptions, settings::IFileStore* = nullptr);
    ~DynamicIslandSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    void Open();
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    std::optional<std::wstring> HandleNotifications(std::wstring_view);
    std::wstring NotificationsState() const;
    void PollNotifications();
    std::wstring State() const;
    void Update(dynamic_island::Media);
    // 剪贴板和播放控件独立于媒体时间线刷新。
    void RefreshControls();
    void SetEnglish(bool);
    void RefreshTodos();
    // Re-reads the weather component for compact widgets.
    void RefreshWeather();
    void ReleasePreview();
    bool ShowNotice(const std::string& taskId,const std::wstring& title,const std::wstring& time);
    const widget::Preferences& Snapshot() const;
    void Shutdown();
    bool Running() const;
    // Atomic consumer state, safe for the music worker to query.
    bool AnalysisActive() const;
    HWND Handle() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
