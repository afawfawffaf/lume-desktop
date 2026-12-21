#include "apps/shell/wallpaper_session.h"
#include "apps/shell/wallpaper_resource_monitor.h"
#include "platform/windows/text_util.h"
#include "platform/windows/shell_surface.h"
#include "core/wallpaper/library.h"
#include "core/wallpaper/playback_preferences.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/mpv_process_controller.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/wallpaper/download.h"
#include "platform/windows/wallpaper/media_server.h"
#include "platform/windows/wallpaper/workshop.h"
#include "platform/windows/wallpaper/static_image.h"
#include "platform/windows/wallpaper/system_wallpaper.h"
#include "vendor/nlohmann/json.hpp"
#include <shobjidl.h>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <optional>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
namespace lume::shell {
bool detail::WallpaperDisplayCovered(const RECT& display,const std::vector<WallpaperCoverageWindow>& windows,
                                     bool desktopForeground) {
    if(desktopForeground)return false;
    for(const auto& window:windows) {
        if(window.shellOverlay)continue;
        const auto& bounds=window.bounds;
        if(bounds.left>display.left+2||bounds.top>display.top+2||
            bounds.right<display.right-2||bounds.bottom<display.bottom-2)continue;
        // A game may remain visible and unminimized behind Show Desktop. Once
        // the desktop above it is reached in Z order it cannot cover this screen.
        return !window.desktop;
    }
    return false;
}
namespace {
using Json=nlohmann::json;
using namespace platform::windows;
namespace net=platform::windows::wallpaper;
namespace fs=std::filesystem;
using Action=ui::WallpaperAction;
constexpr UINT NotifyMessage=WM_APP+111;
constexpr std::size_t MaxImportFiles=32;
struct ImportPathLess {
    bool operator()(const std::wstring& left,const std::wstring& right)const {
        return CompareStringOrdinal(left.data(),static_cast<int>(left.size()),
            right.data(),static_cast<int>(right.size()),TRUE)==CSTR_LESS_THAN;
    }
};
struct ScheduleEntry {
    std::string time; // "HH:MM" local time, 24-hour clock
    std::string id;   // workshop project id ("we-<workshop id>")
};
using lume::text::Wide;
using lume::text::Utf8;
std::string Kind(lume::wallpaper::MediaKind value) {
    return value==lume::wallpaper::MediaKind::Video?"video":"image";
}
bool ValidScheduleTime(const std::string& time) {
    return time.size()==5&&time[2]==':'&&time[0]>='0'&&time[0]<='2'&&time[1]>='0'&&time[1]<='9'&&
        time[3]>='0'&&time[3]<='5'&&time[4]>='0'&&time[4]<='9'&&(time[0]!='2'||time[1]<='3');
}
std::string WorkshopIdFromPath(const fs::path& path) {
    const auto text=path.generic_u8string();
    std::size_t position=0;
    while((position=text.find("431960/",position))!=std::string::npos){
        const auto start=position+7,end=text.find('/',start);
        const auto number=text.substr(start,end==std::string::npos?std::string::npos:end-start);
        if(!number.empty()&&number.size()<=20&&std::all_of(number.begin(),number.end(),
            [](unsigned char c){return c>='0'&&c<='9';}))return "we-"+number;
        position=start;
    }
    const auto folder=path.parent_path().filename().u8string();
    if(!folder.empty()&&folder.size()<=20&&std::all_of(folder.begin(),folder.end(),
        [](unsigned char c){return c>='0'&&c<='9';}))return "we-"+folder;
    return {};
}
std::vector<int> ParsePlaylistKeys(const std::string& text) {
    std::vector<int> keys;
    std::size_t position=0;
    while(position<text.size()&&keys.size()<=4) {
        const auto comma=text.find(',',position);
        const auto part=text.substr(position,comma==std::string::npos?std::string::npos:comma-position);
        if(!part.empty()) {
            try {
                const int value=std::stoi(part);
                if(value>0&&value<256)keys.push_back(value);
                else return {};
            }catch(...){return {};}
        }
        if(comma==std::string::npos)break;
        position=comma+1;
    }
    return keys.size()<=4?keys:std::vector<int>{};
}
// Lume owns these lists and hotkeys, including lists made entirely of Workshop items.
using PlaylistDurations=std::map<std::string,int>;
PlaylistDurations ReadDurations(const Json& doc,const std::vector<std::string>& ids) {
    PlaylistDurations result;
    const auto values=doc.find("durations");
    if(values!=doc.end()&&values->is_object())for(const auto& id:ids){
        const auto value=values->find(id);
        if(value!=values->end()&&value->is_number_integer()&&*value>=1&&*value<=1440)
            result[id]=value->get<int>();
    }
    return result;
}
struct PlaylistSettings {
    int delay=60;
    std::string order="sorted",mode="timer",time="08:00";
    bool autoPlay=true;

    Json Serialize() const {
        return {{"delay",delay},{"order",order},{"mode",mode},{"time",time},{"autoPlay",autoPlay}};
    }
    void Read(const Json& settings) {
        if(!settings.is_object())return;
        delay=std::clamp(settings.value("delay",60),1,1440);
        const auto sequence=settings.value("order",std::string{});
        if(sequence=="random"||sequence=="shuffle")order=sequence;
        if(settings.value("mode",std::string{})=="daily")mode="daily";
        const auto at=settings.value("time",std::string{});
        if(ui::ValidWallpaperTime(at))time=at;
        autoPlay=settings.value("autoPlay",true);
    }
};
std::int64_t WallTimeMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
// Rebuild tomorrow's local clock time, even across a daylight saving change.
std::int64_t NextDailySwitch(const std::string& time) {
    const auto now=std::time(nullptr);
    std::tm local{};
    localtime_s(&local,&now);
    local.tm_hour=std::stoi(time.substr(0,2));
    local.tm_min=std::stoi(time.substr(3,2));
    local.tm_sec=0;
    local.tm_isdst=-1;
    auto target=local;
    auto next=std::mktime(&target);
    if(next<=now){
        ++local.tm_mday;
        next=std::mktime(&local);
    }
    return next*1000LL;
}
struct SavedPlaylist {
    PlaylistDurations durations;
    std::vector<fs::path> items; // Paths from older local saves without IDs.
    std::vector<std::string> ids;
    std::string name;
    PlaylistSettings settings;
    std::vector<int> keys;
};
Json SavedPlaylistJson(const SavedPlaylist& playlist) {
    Json items=Json::array();
    for(const auto& item:playlist.items)items.push_back(item.generic_u8string());
    Json ids=Json::array();
    for(const auto& id:playlist.ids)ids.push_back(id);
    Json keys=Json::array();
    for(const int key:playlist.keys)keys.push_back(key);
    return {{"items",std::move(items)},{"ids",std::move(ids)},{"durations",playlist.durations},{"name",playlist.name},
        {"settings",playlist.settings.Serialize()},{"keys",std::move(keys)}};
}
SavedPlaylist ParseSavedPlaylist(const Json& item) {
    SavedPlaylist playlist;
    if(!item.is_object())return playlist;
    playlist.name=item.value("name",std::string{});
    if(item.contains("items")&&item["items"].is_array()) {
        for(const auto& value:item["items"])if(value.is_string()&&playlist.items.size()<256)
            playlist.items.push_back(fs::u8path(value.get<std::string>()));
    }
    if(item.contains("ids")&&item["ids"].is_array()) {
        for(const auto& value:item["ids"])if(value.is_string()&&playlist.ids.size()<64) {
            const auto id=value.get<std::string>();
            if(ui::ValidWallpaperId(id))playlist.ids.push_back(id);
        }
    }
    playlist.durations=ReadDurations(item,playlist.ids);
    if(item.contains("settings"))playlist.settings.Read(item["settings"]);
    if(item.contains("keys")&&item["keys"].is_array()) {
        for(const auto& key:item["keys"]) {
            if(key.is_number_integer()) {
                const int value=key.get<int>();
                if(value>0&&value<256&&playlist.keys.size()<4)playlist.keys.push_back(value);
            }
        }
    }
    return playlist;
}
bool HotkeyParts(const std::vector<int>& keys,UINT& modifiers,UINT& key) {
    modifiers=0;key=0;
    for(const int code:keys) {
        switch(code) {
        case 16:modifiers|=MOD_SHIFT;break;
        case 17:modifiers|=MOD_CONTROL;break;
        case 18:modifiers|=MOD_ALT;break;
        case 91:modifiers|=MOD_WIN;break;
        default:
            if(key)return false;
            if((code>=0x30&&code<=0x39)||(code>=0x41&&code<=0x5A)||(code>=0x70&&code<=0x7B))key=static_cast<UINT>(code);
            else return false;
        }
    }
    return key!=0;
}
std::string ChooseMedia(HWND owner) {
    IFileOpenDialog* dialog=nullptr;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return {};
    const COMDLG_FILTERSPEC filters[]={
        {L"壁纸视频和图片",L"*.mp4;*.webm;*.mkv;*.mov;*.avi;*.jpg;*.jpeg;*.png;*.webp;*.bmp"}
    };
    dialog->SetOptions(FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_DONTADDTORECENT);
    dialog->SetFileTypes(1,filters);dialog->SetTitle(L"导入本地壁纸");
    std::string result;
    if(SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item=nullptr;
        if(SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path=nullptr;
            if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))){result=Utf8(path);CoTaskMemFree(path);}
            item->Release();
        }
    }
    dialog->Release();return result;
}
}
bool detail::WallpaperDisplayCoveredNative(const RECT& display) {
    const auto shell=GetShellWindow();
    DWORD shellPid=0;if(shell)GetWindowThreadProcessId(shell,&shellPid);
    struct Context {DWORD shellPid;RECT display;std::vector<detail::WallpaperCoverageWindow> windows;};
    Context context{shellPid,display,{}};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& context=*reinterpret_cast<Context*>(data);
        if(!IsWindowVisible(window)||IsIconic(window))return TRUE;
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        if(pid==GetCurrentProcessId())return TRUE;
        wchar_t name[128]{};GetClassNameW(window,name,128);
        const bool desktop=pid==context.shellPid&&(wcscmp(name,L"Progman")==0||wcscmp(name,L"WorkerW")==0);
        if(wcscmp(name,L"Shell_TrayWnd")==0||wcscmp(name,L"Shell_SecondaryTrayWnd")==0)return TRUE;
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if(!desktop&&((style&(WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT))||
            (GetWindow(window,GW_OWNER)&&!(style&WS_EX_APPWINDOW))))return TRUE;
        DWORD cloaked=0;DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));if(cloaked)return TRUE;
        RECT bounds{};if(!GetWindowRect(window,&bounds))return TRUE;
        // Query process identity only for windows that can cover this display.
        // Taskbar thumbnails, Start and search are transparent shell surfaces,
        // so they must not pause/recreate a video playing behind them.
        const auto& screen=context.display;
        const bool covers=bounds.left<=screen.left+2&&bounds.top<=screen.top+2&&
            bounds.right>=screen.right-2&&bounds.bottom>=screen.bottom-2;
        const bool overlay=!desktop&&covers&&platform::windows::shell_surface::ShellSurface(window);
        context.windows.push_back({bounds,desktop,overlay});
        return TRUE;
    },reinterpret_cast<LPARAM>(&context));
    // The Explorer desktop in front means the user has explicitly returned to
    // it, even when a borderless game leaves its WS_VISIBLE flag set behind it.
    bool desktopForeground=false;
    const auto foreground=GetAncestor(GetForegroundWindow(),GA_ROOT);
    if(foreground) {
        DWORD pid=0;GetWindowThreadProcessId(foreground,&pid);
        wchar_t name[128]{};GetClassNameW(foreground,name,128);
        RECT bounds{};
        desktopForeground=pid==shellPid&&(wcscmp(name,L"Progman")==0||wcscmp(name,L"WorkerW")==0)&&
            GetWindowRect(foreground,&bounds)&&bounds.left<=display.left+2&&bounds.top<=display.top+2&&
            bounds.right>=display.right-2&&bounds.bottom>=display.bottom-2;
    }
    return WallpaperDisplayCovered(display,context.windows,desktopForeground);
}
struct WallpaperSession::Impl {
    HINSTANCE instance;WallpaperSessionOptions options;Notify notify;
    HWND window=nullptr;HANDLE wake=nullptr,actorFinished=nullptr;HPOWERNOTIFY power=nullptr;
    std::thread actor,network;
    std::atomic<bool> stopping{false},cancel{false},work{false},locked{false},suspended{false},displayOff{false},rejected{false};
    std::atomic<std::uint64_t> resumeGeneration{0};
    std::atomic<std::uint64_t> gpuRefreshGeneration{0};
    std::atomic<bool> initializing{false};
    std::atomic<unsigned> pendingCommands{0};
    std::atomic<std::uint64_t> importCancellation{0};
    mutable std::mutex queueMutex,snapshotMutex;
    struct Job {std::uint64_t sequence;std::function<void()> run;};
    std::deque<Job> jobs,completions;
    struct BalancedRequest {
        std::mutex mutex;
        std::condition_variable ready;
        enum class Status {Queued,Running,Done};
        Status status=Status::Queued;
        bool result=false;
        const bool enabled;
        const std::chrono::steady_clock::time_point deadline=
            std::chrono::steady_clock::now()+std::chrono::seconds(2);
        explicit BalancedRequest(bool enabled):enabled(enabled){}
        void CancelPending() {
            std::lock_guard<std::mutex> lock(mutex);
            if(status==Status::Queued){status=Status::Done;ready.notify_all();}
        }
    };
    std::vector<std::shared_ptr<BalancedRequest>> balancedRequests;
    bool acceptingBalanced=false,balancedMode=false,balancedConfirmed=false;
    std::uint64_t nextJob=0,downloadGeneration=0;
    Json snapshot=Json::object(),pendingSnapshot=Json::object();
    Json latestProgress;
    bool notifyPending=false,fullNotification=false;
    std::unique_ptr<MpvProcessController> controller;
    WallpaperMediaServer media;
    WallpaperMediaServer workshopCovers{"",lume::wallpaper::kMaxLibraryItems};
    net::WorkshopIndex workshop;
    bool workshopScanned=false;
    std::vector<ScheduleEntry> schedule;
    bool scheduleEnabled=false;
    std::string lastScheduleKey;
    std::vector<std::string> playlist;
    Json playlistSaved=Json::array();
    std::vector<SavedPlaylist> savedPlaylists;
    std::map<int,std::string> playlistHotkeys;
    std::string playlistName="Lume";
    int playlistIndex=-1;
    bool playlistEnabled=false;
    PlaylistSettings playlistSettings;
    std::int64_t dailySwitchAt=0;
    std::set<std::string> playlistPlayed;
    PlaylistDurations playlistDurations;
    std::vector<std::string> playlistHistory;
    ULONGLONG playlistAppliedAt=0,playlistPausedElapsed=0;
    LocalSettingsFileStore files;
    lume::wallpaper::PlaybackPreferencesStore preferencesStore{files};
    lume::wallpaper::PlaybackPreferences preferences;
    lume::wallpaper::Library library;
    using Catalog=lume::wallpaper::CatalogResult;
    // Only the actor replaces the immutable catalog. The account lookup shares
    // the version associated with the last published page state.
    std::shared_ptr<const Catalog> catalog=std::make_shared<Catalog>();
    std::shared_ptr<const Catalog> publishedCatalog=catalog;
    std::string catalogJson="[]";
    bool pendingCatalog=false,managerOpen=true;
    std::vector<MpvDisplay> displays;
    std::map<std::uint64_t,std::string> errors;
    std::map<std::uint64_t,unsigned> retries;
    std::map<std::uint64_t,ULONGLONG> retryAfter;
    std::map<std::uint64_t,ULONGLONG> healthySince;
    std::map<std::uint64_t,ULONGLONG> systemPausedSince;
    std::map<std::uint64_t,ULONGLONG> lastPlayerRebuildAt;
    std::map<std::uint64_t,std::uint64_t> lastPlayerGpuGeneration;
    std::set<std::uint64_t> pendingGpuRefresh;
    std::set<std::uint64_t> parked;
    std::uint64_t observedResumeGeneration=0;
    // Right after sign-in Lume can start before Explorer has a desktop to
    // attach to. Until this tick that case is retried every DesktopRetryMs and
    // does not count as one of the three retries for a failing player.
    ULONGLONG desktopWaitUntil=0;
    static constexpr ULONGLONG DesktopRetryMs=500,DesktopWaitMs=60000;
    static constexpr ULONGLONG RecoveryRetryMs=5000,RecoveryCooldownMs=30000,RecoveryHealthyMs=60000,ParkAfterMs=30000,
        ResumeCoalesceMs=3000;
    static constexpr std::uint64_t MpvSoftMemoryLimit=1024ull<<20,MpvHardMemoryLimit=2048ull<<20;
    static constexpr ULONGLONG HeartbeatMs=10*60*1000;
    ULONGLONG lastHeartbeat=0;
    std::unique_ptr<WallpaperResourceMonitor> resourceMonitor;
    Json frames;
    bool framesLoaded=false;
    std::map<std::uint64_t,std::uint64_t> lastPrivate;
    bool Inactive()const{return locked.load()||suspended.load()||displayOff.load();}
    ULONGLONG Interval(ULONGLONG normal)const{
        if(options.verification&&options.verificationParent&&options.verificationRecoveryMilliseconds)
            return std::max<ULONGLONG>(1,normal*std::max(100u,options.verificationRecoveryMilliseconds)/RecoveryCooldownMs);
        return normal;
    }
    bool Covered(const MpvDisplay& display)const{
        if(options.verification)return options.verificationParent&&options.verificationFullscreen?
            options.verificationFullscreen(display.id):false;
        return detail::WallpaperDisplayCoveredNative(display.bounds);
    }
    void ResetRecovery(std::uint64_t id,ULONGLONG now){
        retries[id]=0;retryAfter[id]=now;healthySince.erase(id);
    }
    void RecoveryAttempt(std::uint64_t id,ULONGLONG now){
        auto& count=retries[id];if(count<3)++count;
        retryAfter[id]=now+Interval(count>=3?RecoveryCooldownMs:RecoveryRetryMs);
        healthySince.erase(id);
    }
    bool WaitingForDesktop()const{
        if(GetTickCount64()>=desktopWaitUntil)return false;
        for(const auto& [id,failure]:errors)if(failure=="MPV_DESKTOP_NOT_READY")return true;
        return false;
    }
    std::set<std::uint64_t> automaticPause;
    std::map<std::string,std::string> mediaUrls;
    std::vector<std::uint64_t> pendingApplyTargets;
    std::string previewId,loadStatus="fresh",error,catalogStatus="idle",catalogError;
    Json download={{"id",""},{"status","idle"},{"received",0},{"total",0},{"error",""}};
    bool writable=true,networkBusy=false,playerAvailable=false,catalogDirty=true,libraryDirty=true;
    // Whether this session may own the desktop layer. Fixed for the session:
    // the player is reparented into WorkerW at start, which cannot be undone
    // safely while Explorer and other wallpaper tools hold it.
    bool playWallpaper=true;
    bool catalogChecked=false;
    std::vector<std::pair<std::string,std::string>> pendingDownloadRecords;
    struct Admission { std::string id, source; std::uint64_t generation = 0; };
    std::vector<Admission> pendingAdmissions;
    std::shared_ptr<bool> admissionAlive = std::make_shared<bool>(true); // UI-thread gate.
    std::uint64_t revision=0;
    Impl(HINSTANCE instance,WallpaperSessionOptions options,Notify notify)
        :instance(instance),options(std::move(options)),notify(std::move(notify)),
        library(this->options.root){}
    std::string SettingsPath()const{return (fs::u8path(options.root)/"preferences.json").u8string();}
    static LRESULT CALLBACK WindowProc(HWND window,UINT message,WPARAM w,LPARAM l) {
        auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if(message==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(window,message,w,l);
        if(message==NotifyMessage) {
            std::wstring update;
            std::vector<std::pair<std::string,std::string>> records;
            std::vector<Admission> admissions;
            {
                std::lock_guard<std::mutex> lock(self->snapshotMutex);
                update=self->fullNotification?self->EncodeSnapshot(self->pendingSnapshot,self->pendingCatalog):Wide(Json{{"version",1},{"type","wallpaper-progress"},
                    {"download",self->latestProgress}}.dump());
                self->pendingSnapshot=Json::object();self->pendingCatalog=false;
                self->notifyPending=false;self->fullNotification=false;
                records.swap(self->pendingDownloadRecords);
                admissions.swap(self->pendingAdmissions);
            }
            if(!self->stopping&&self->options.downloadCompleted)for(auto& record:records) {
                try {self->options.downloadCompleted(std::move(record.first),std::move(record.second));}
                catch (...) {lume::platform::windows::diag::Log("wallpaper","caught: wallpaper download completed callback");}
            }
            if (!self->stopping) for (auto& request : admissions) {
                const auto alive = self->admissionAlive;
                const auto id = request.id; const auto generation = request.generation;
                self->options.authorizeDownload(std::move(request.id), std::move(request.source),
                    [self, alive, id, generation](std::string failure) {
                        if (!*alive) return;
                        self->Complete([self, id, generation, failure=std::move(failure)] {
                            if (generation != self->downloadGeneration) return;
                            if (self->cancel || !failure.empty()) {
                                self->networkBusy=false; self->pendingApplyTargets.clear();
                                self->download["status"]=self->cancel || failure=="WALLPAPER_CANCELLED" ? "cancelled" : "failed";
                                self->download["error"]=self->cancel ? "WALLPAPER_CANCELLED" : failure;
                                self->Publish(); return;
                            }
                            const auto item=std::find_if(self->catalog->items.begin(),self->catalog->items.end(),[&](const auto& i){return i.id==id;});
                            if(item!=self->catalog->items.end())self->StartDownload(*item,generation);
                        });
                    });
            }
            if(!self->stopping&&self->notify)self->notify(update);
            return 0;
        }
        if(message==WM_WTSSESSION_CHANGE) {
            if(w==WTS_SESSION_LOCK)self->locked=true;
            if(w==WTS_SESSION_UNLOCK){
                const bool wasInactive=self->Inactive();
                self->locked=false;self->suspended=false;self->displayOff=false;
                if(wasInactive)++self->gpuRefreshGeneration;
                ++self->resumeGeneration;
            }
            SetEvent(self->wake);return 0;
        }
        if(message==WM_POWERBROADCAST) {
            if(w==PBT_APMSUSPEND)self->suspended=true;
            if(w==PBT_APMRESUMEAUTOMATIC||w==PBT_APMRESUMESUSPEND){
                const bool wasSuspended=self->suspended.exchange(false);
                const bool wasDisplayOff=w==PBT_APMRESUMESUSPEND&&self->displayOff.exchange(false);
                if(wasSuspended||wasDisplayOff)++self->gpuRefreshGeneration;
                ++self->resumeGeneration;
            }
            if(w==PBT_POWERSETTINGCHANGE&&l) {
                const auto setting=reinterpret_cast<POWERBROADCAST_SETTING*>(l);
                if(setting->DataLength==sizeof(DWORD)&&IsEqualGUID(setting->PowerSetting,GUID_CONSOLE_DISPLAY_STATE)){
                    const bool off=*reinterpret_cast<const DWORD*>(setting->Data)==0;
                    if(self->displayOff.exchange(off)&&!off){++self->gpuRefreshGeneration;++self->resumeGeneration;}
                }
            }
            SetEvent(self->wake);return TRUE;
        }
        if(message==WM_DISPLAYCHANGE){++self->gpuRefreshGeneration;++self->resumeGeneration;SetEvent(self->wake);return 0;}
        return DefWindowProcW(window,message,w,l);
    }
    bool Enqueue(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(queueMutex);
        if(stopping||!wake)return false;
        if(jobs.size()>=64){rejected=true;SetEvent(wake);return false;}
        jobs.push_back({++nextJob,std::move(job)});++pendingCommands;SetEvent(wake);return true;
    }
    void CancelBalancedRequests() {
        // queueMutex also serializes admission with Restore/Shutdown.
        acceptingBalanced=false;
        for(const auto& request:balancedRequests)request->CancelPending();
    }
    void ConfirmUnchangedBalancedRequests() {
        // queueMutex is held. Only the actor confirms a policy; startup file
        // I/O and first frames need not finish to acknowledge that same policy.
        if(stopping||!balancedConfirmed)return;
        for(const auto& request:balancedRequests) {
            std::lock_guard<std::mutex> lock(request->mutex);
            if(request->status==BalancedRequest::Status::Done)continue;
            if(request->status!=BalancedRequest::Status::Queued)break;
            if(std::chrono::steady_clock::now()<request->deadline) {
                // A later no-op cannot overtake an earlier actual mode change.
                if(request->enabled!=balancedMode)break;
                request->result=true;
            }
            request->status=BalancedRequest::Status::Done;
            request->ready.notify_all();
        }
    }
    bool SetBalancedMode(bool enabled) {
        auto request=std::make_shared<BalancedRequest>(enabled);
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if(stopping||!acceptingBalanced)return false;
            if(balancedConfirmed&&balancedMode==enabled&&
                std::all_of(balancedRequests.begin(),balancedRequests.end(),[](const auto& pending) {
                    std::lock_guard<std::mutex> lock(pending->mutex);
                    return pending->status==BalancedRequest::Status::Done;
                }))return true;
            if(jobs.size()>=64)return false;
            jobs.push_back({++nextJob,[this,request,enabled] {
                {
                    std::lock_guard<std::mutex> lock(request->mutex);
                    if(request->status!=BalancedRequest::Status::Queued)return;
                    if(stopping||std::chrono::steady_clock::now()>=request->deadline) {
                        request->status=BalancedRequest::Status::Done;request->ready.notify_all();return;
                    }
                    request->status=BalancedRequest::Status::Running;
                    request->ready.notify_all();
                }
                bool applied=false;
                try {applied=controller->SetBalancedMode(enabled);}catch(...){lume::platform::windows::diag::Log("wallpaper","caught: balanced mode toggle callback");}
                {
                    std::lock_guard<std::mutex> queueLock(queueMutex);
                    if(applied){balancedMode=enabled;balancedConfirmed=true;}
                    {
                        std::lock_guard<std::mutex> lock(request->mutex);
                        request->result=applied;request->status=BalancedRequest::Status::Done;
                    }
                    if(applied)ConfirmUnchangedBalancedRequests();
                }
                request->ready.notify_all();
            }});
            balancedRequests.push_back(request);
            ++pendingCommands;SetEvent(wake);
        }
        bool result=false;
        {
            std::unique_lock<std::mutex> lock(request->mutex);
            request->ready.wait_until(lock,request->deadline,[&]{
                return request->status!=BalancedRequest::Status::Queued;
            });
            if(request->status==BalancedRequest::Status::Queued)
                request->status=BalancedRequest::Status::Done;
            // Once claimed by the actor, only its bounded transaction may
            // decide the result. A caller timeout cannot race a late commit.
            request->ready.wait(lock,[&]{return request->status==BalancedRequest::Status::Done;});
            result=request->result;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            balancedRequests.erase(std::remove(balancedRequests.begin(),balancedRequests.end(),request),
                balancedRequests.end());
        }
        return result;
    }
    void Complete(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(queueMutex);
        if(stopping||!wake)return;
        // Only one network operation exists; terminal callbacks never share
        // the bounded, user-controlled page-command queue.
        completions.push_back({++nextJob,std::move(job)});++pendingCommands;SetEvent(wake);
    }
    // snapshotMutex protects the compact UTF-8 array. Both snapshot objects
    // omit it, so a queued notification never clones thousands of JSON nodes.
    std::wstring EncodeSnapshot(const Json& value,bool includeCatalog)const {
        auto text=value.dump();
        if(includeCatalog) {
            // Both callers pass a nonempty object. Each array entry was
            // escaped by Json::dump on the actor before publication.
            text.pop_back();
            text+=",\"catalog\":";
            text+=catalogJson;
            text+='}';
        }
        return Wide(text);
    }
    std::wstring Snapshot()const {
        std::lock_guard<std::mutex> lock(snapshotMutex);
        return snapshot.empty()?std::wstring{}:EncodeSnapshot(snapshot,true);
    }
    bool NotificationPending()const {
        std::lock_guard<std::mutex> lock(snapshotMutex);
        return notifyPending;
    }
    void PublishProgress() {
        bool post=false;
        {
            std::lock_guard<std::mutex> lock(snapshotMutex);
            latestProgress=download;
            snapshot["download"]=download;
            if(fullNotification)pendingSnapshot["download"]=download;
            if(!notifyPending){notifyPending=true;post=true;}
        }
        if(post&&window&&!stopping)PostMessageW(window,NotifyMessage,0,0);
    }
    void RefreshWorkshop() {
        if(options.verification)return;
        auto next=net::ScanWorkshop(net::SteamWorkshopRoots(),stopping);
        if(stopping)return;
        workshopCovers.Stop();
        for(auto& [id,project]:next.projects){
            if(stopping)return;
            if(!project.cover.empty())project.thumbnail=workshopCovers.Register(id,project.Source(true));
        }
        workshop=std::move(next);
        workshopScanned=true;
        libraryDirty=true;
        diag::Log("wallpaper","workshop projects="+std::to_string(workshop.projects.size())+
            " skipped="+std::to_string(workshop.skipped));
    }
    std::string Url(const lume::wallpaper::LibraryEntry& entry)const {
        const auto found=mediaUrls.find(entry.item.id);
        if(found!=mediaUrls.end())return found->second;
        if(!entry.protectedMedia)return "https://lume-wallpaper.local/"+fs::u8path(entry.localPath).filename().u8string();
        return {};
    }
    lume::wallpaper::LibraryResult ResolveProtected(const lume::wallpaper::LibraryEntry& entry) {
        if(const auto it=mediaUrls.find(entry.item.id);it!=mediaUrls.end())return {true,entry.item.id,it->second,{}};
        std::string failure;
        auto reader=net::EncryptedMediaReader::Open(options.root,entry.localPath,failure);
        if(!reader)return {false,entry.item.id,{},failure};
        WallpaperMediaSource source;source.bytes=reader->Size();
        source.extension=lume::wallpaper::MediaExtension(entry.item);
        if(!source.extension.empty()&&source.extension.front()=='.')source.extension.erase(0,1);
        if(source.extension=="jpg"||source.extension=="jpeg")source.contentType="image/jpeg";
        else if(source.extension=="png")source.contentType="image/png";
        else if(source.extension=="webp")source.contentType="image/webp";
        else if(source.extension=="bmp")source.contentType="image/bmp";
        else if(source.extension=="webm")source.contentType="video/webm";
        else if(source.extension=="mkv")source.contentType="video/x-matroska";
        else source.contentType="video/mp4";
        source.read=[reader](std::uint64_t offset,char* buffer,std::size_t capacity,std::size_t& read){
            return reader->Read(offset,buffer,capacity,read);
        };
        net::StaticImageSource staticSource{source.bytes,source.read};
        auto url=media.Register(entry.item.id,std::move(source));
        if(url.empty())return {false,entry.item.id,{},"WALLPAPER_MEDIA_SERVER"};
        if(entry.item.kind==lume::wallpaper::MediaKind::Image) {
            const auto slash=url.rfind('/');
            const auto prefix=slash==std::string::npos?std::string{}:url.substr(0,slash+1);
            if(!controller->AllowMediaUrlPrefix(prefix)||
                !controller->AllowStaticImageSource(url,std::move(staticSource))) {
                controller->RevokeMediaUrlPrefix(prefix);media.Remove(entry.item.id);
                return {false,entry.item.id,{},"WALLPAPER_MEDIA_CAPABILITY"};
            }
        }
        mediaUrls[entry.item.id]=url;catalogDirty=true;libraryDirty=true;
        return {true,entry.item.id,url,{}};
    }
    void ReleaseMedia() {
        std::set<std::string> retained;
        if(!previewId.empty())retained.insert(previewId);
        for(const auto& pref:preferences.displays)if(controller->IsRunning(pref.display))retained.insert(pref.wallpaperId);
        for(auto it=mediaUrls.begin();it!=mediaUrls.end();) {
            if(!retained.count(it->first)){
                const auto slash=it->second.rfind('/');
                if(slash!=std::string::npos)controller->RevokeMediaUrlPrefix(it->second.substr(0,slash+1));
                media.Remove(it->first);it=mediaUrls.erase(it);catalogDirty=true;libraryDirty=true;
            }
            else ++it;
        }
    }
    void Publish(bool complete=false) {
        UpdateResourceMonitor();
        if(complete){catalogDirty=true;libraryDirty=true;}
        Json local=Json::array(),screens=Json::array();
        std::string items;
        if(catalogDirty) {
            items.reserve(catalog->items.size()*384+2);
            items+='[';
        }
        std::map<std::string,const lume::wallpaper::LibraryEntry*> storedById;
        if(catalogDirty)for(const auto& entry:library.Items())storedById.emplace(entry.item.id,&entry);
        if(catalogDirty)for(const auto& item:catalog->items) {
            const auto found=storedById.find(item.id);
            const auto* stored=found==storedById.end()?nullptr:found->second;
            // A video not downloaded yet previews from its short clip when the
            // catalog has one; the page only shows this URL, never downloads it.
            const auto& remote=item.previewUrl.empty()?item.mediaUrl:item.previewUrl;
            Json record={{"id",item.id},{"title",item.title},{"kind",Kind(item.kind)},{"thumbnail",item.thumbnailUrl},
                {"url",stored?Url(*stored):remote},{"width",item.width},{"height",item.height},{"bytes",item.sizeBytes},
                {"libraryId",stored?item.id:""}};
            if(!item.heroThumbnailUrl.empty())record["heroThumbnail"]=item.heroThumbnailUrl;
            if(item.homeOrder)record["homeOrder"]=*item.homeOrder;
            if(items.size()>1)items+=',';
            items+=record.dump();
        }
        if(catalogDirty)items+=']';
        if(libraryDirty)for(const auto& entry:library.Items()) {
            std::error_code ec;
            Json record={{"id",entry.item.id},{"title",entry.item.title},{"kind",Kind(entry.item.kind)},
                {"thumbnail",entry.item.thumbnailUrl},{"url",Url(entry)},{"bytes",entry.item.sizeBytes},
                {"official",!entry.imported},{"width",entry.item.width},{"height",entry.item.height},
                {"missing",!fs::is_regular_file(fs::u8path(entry.localPath),ec)}};
            if(!entry.item.heroThumbnailUrl.empty())record["heroThumbnail"]=entry.item.heroThumbnailUrl;
            if(entry.item.homeOrder)record["homeOrder"]=*entry.item.homeOrder;
            local.push_back(std::move(record));
        }
        if(libraryDirty)for(const auto& [id,project]:workshop.projects) {
            if(storedById.count(id) || (!catalogDirty && library.Find(id)))continue;
            const auto preview=mediaUrls.find(id);
            local.push_back({{"id",id},{"title",project.title},{"kind","video"},{"workshop",true},
                {"workshopType",project.type},
                {"thumbnail",project.thumbnail},{"url",preview==mediaUrls.end()?"":preview->second},
                {"bytes",project.bytes},{"official",false},{"missing",!project.Available()}});
        }
        for(const auto& display:displays) {
            const auto pref=std::find_if(preferences.displays.begin(),preferences.displays.end(),[&](const auto& p){return p.display==display.id;});
            const bool has=pref!=preferences.displays.end(),running=parked.count(display.id)||(controller&&controller->IsRunning(display.id));
            const bool paused=has&&(pref->paused||automaticPause.count(display.id));
            screens.push_back({{"id",std::to_string(display.id)},{"name",Utf8(display.name)},
                {"width",display.bounds.right-display.bounds.left},{"height",display.bounds.bottom-display.bounds.top},
                {"primary",display.primary},{"wallpaperId",has?pref->wallpaperId:""},
                {"state",!errors[display.id].empty()?"failed":running?(paused?"paused":"playing"):"stopped"},
                {"autoPaused",automaticPause.count(display.id)!=0},{"fit",!has||pref->cover?"cover":"contain"},
                {"volume",has?pref->volume:0},{"error",errors[display.id]}});
        }
        // A parked, temporarily disconnected or cooling-down display still
        // needs the actor to resume it later, even when no player process exists.
        const bool recoveryPending=!preferences.displays.empty();
        const bool scheduleActive=scheduleEnabled&&!schedule.empty();
        const bool playlistActive=playlistEnabled&&!playlist.empty();
        work=networkBusy||recoveryPending||scheduleActive||playlistActive||(controller&&!controller->ActiveDisplays().empty());
        Json scheduled=Json::array();
        for(const auto& entry:schedule)scheduled.push_back({{"time",entry.time},{"id",entry.id}});
        const auto remaining=PlaylistRemaining(GetTickCount64());
        const auto epochMs=WallTimeMs();
        Json playlistItems=Json::array();
        for(const auto& id:playlist)playlistItems.push_back(id);
        Json update={{"version",1},{"type","wallpaper-state"},{"revision",++revision},
            {"status",networkBusy?"busy":"idle"},{"error",error},{"loadStatus",loadStatus},
            {"playerAvailable",playerAvailable},{"catalogStatus",catalogStatus},{"catalogError",catalogError},
            {"displays",std::move(screens)},{"download",download},
            {"pauseFullscreen",preferences.pauseFullscreen},
            {"schedule",{{"enabled",scheduleEnabled},{"entries",std::move(scheduled)}}},
            {"playlist",{{"enabled",playlistEnabled},{"delay",playlistSettings.delay},
                {"mode",playlistSettings.mode},{"time",playlistSettings.time},{"order",playlistSettings.order},{"name",playlistName},
                {"durations",playlistDurations},{"remainingMs",remaining},
                {"switchAt",playlistEnabled&&playlistIndex>=0&&playlist.size()>1?epochMs+remaining:0},
                {"items",std::move(playlistItems)},{"index",playlistIndex}}},
            {"playlistSaved",playlistSaved}};
        if(libraryDirty){
            update["library"]=std::move(local);libraryDirty=false;
            if(workshopScanned)update["workshop"]={{"skipped",workshop.skipped},{"enabled",playWallpaper}};
        }
        if(complete||!snapshot.contains("likedIds"))update["likedIds"]=Json::array();
        bool post=false;
        {
            std::lock_guard<std::mutex> lock(snapshotMutex);
            // Keep a complete snapshot for reopening the page, but only send
            // changed collections across WebView's JSON boundary.
            if(!managerOpen&&!networkBusy&&catalogChecked) {
                // Retain identity and source URLs until any admission, transfer
                // or refresh has finished. Local playback has its own library.
                catalog=std::make_shared<Catalog>();
                catalogChecked=false;
                catalogStatus="idle";catalogError.clear();
                update["catalogStatus"]=catalogStatus;update["catalogError"]=catalogError;
                items=std::string("[]");catalogDirty=true;
            }
            if(catalogDirty) {
                pendingCatalog=pendingCatalog||complete||snapshot.empty()||catalogJson!=items;
                publishedCatalog=catalog;
                catalogJson=std::move(items);
                catalogDirty=false;
            }
            snapshot.update(update);
            if(notifyPending&&fullNotification)pendingSnapshot.update(update);
            else pendingSnapshot=std::move(update);
            latestProgress=download;
            fullNotification=true;if(!notifyPending){notifyPending=true;post=true;}
        }
        if(post&&window&&!stopping)PostMessageW(window,NotifyMessage,0,0);
    }
    bool StartPlayback(const lume::wallpaper::PlaybackPreference& pref) {
        const bool started=StartPlaybackOnce(pref);
        if(started)ApplySignInStill(pref);
        diag::Log("wallpaper",started?"display "+std::to_string(pref.display)+" playing "+pref.wallpaperId:
            "display "+std::to_string(pref.display)+" failed to play "+pref.wallpaperId+": "+errors[pref.display]);
        return started;
    }
    bool StartPlaybackOnce(const lume::wallpaper::PlaybackPreference& pref) {
        const auto entry=library.Find(pref.wallpaperId);
        const auto linked=workshop.projects.find(pref.wallpaperId);
        if(!entry&&linked==workshop.projects.end()){errors[pref.display]="WALLPAPER_LIBRARY_NOT_FOUND";return false;}
        const bool video=!entry||entry->item.kind==lume::wallpaper::MediaKind::Video;
        if(!entry&&!linked->second.Video()){errors[pref.display]="WALLPAPER_LIBRARY_NOT_FOUND";return false;}
        if(!playerAvailable&&video) {
            errors[pref.display]="WALLPAPER_PLAYER_MISSING";return false;
        }
        if(options.verification&&!options.verificationParent){errors[pref.display]="WALLPAPER_SYSTEM_EFFECTS_DISABLED";return false;}
        lume::wallpaper::LibraryResult resolved;
        if(entry)resolved=library.ResolvePlayablePath(pref.wallpaperId);
        else {
            const auto& project=linked->second;
            if(!project.Available()){errors[pref.display]="WALLPAPER_WORKSHOP_MISSING";return false;}
            resolved={true,pref.wallpaperId,(project.folder/project.file).u8string(),{}};
        }
        if(!resolved.ok){errors[pref.display]=resolved.error;return false;}
        if(resolved.path.find("http://127.0.0.1:")==0) {
            const auto slash=resolved.path.rfind('/');
            if(slash==std::string::npos||!controller->AllowMediaUrlPrefix(resolved.path.substr(0,slash+1))) {
                errors[pref.display]="WALLPAPER_MEDIA_CAPABILITY";return false;
            }
        }
        const auto monitor=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
        const bool autoPause=Inactive()||((balancedMode||preferences.pauseFullscreen)&&
            monitor!=displays.end()&&Covered(*monitor));
        const auto previousPlayer=controller->PlayerIdentity(pref.display);
        const auto refreshGeneration=gpuRefreshGeneration.load();
        if(!controller->Start(pref.display,resolved.path)) {
            // Start either restores the previous media or stops its owned player.
            errors[pref.display]=controller->LastError();return false;
        }
        if(!controller->SetFit(pref.display,pref.cover)||
            !controller->SetVolume(pref.display,pref.volume)||
            !controller->Command(pref.display,(pref.paused||autoPause)?
                lume::wallpaper::MpvCommand::Pause:lume::wallpaper::MpvCommand::Resume)) {
            errors[pref.display]=controller->LastError();controller->Stop(pref.display);return false;
        }
        errors[pref.display].clear();
        parked.erase(pref.display);
        const auto currentPlayer=controller->PlayerIdentity(pref.display);
        // Switching media may reuse the same mpv process. Only a newly created
        // player establishes that its GPU resources belong to this return.
        if(currentPlayer&&(!previousPlayer||currentPlayer->pid!=previousPlayer->pid||
            currentPlayer->createdFileTime!=previousPlayer->createdFileTime)){
            lastPlayerRebuildAt[pref.display]=GetTickCount64();
            lastPlayerGpuGeneration[pref.display]=refreshGeneration;
            pendingGpuRefresh.erase(pref.display);
        }else if(!video)pendingGpuRefresh.erase(pref.display);
        if(autoPause&&!pref.paused)automaticPause.insert(pref.display);else automaticPause.erase(pref.display);
        return true;
    }
    bool Save(const lume::wallpaper::PlaybackPreferences& next) {
        if(!writable||!preferencesStore.Save(SettingsPath(),next)){error="WALLPAPER_SAVE_FAILED";return false;}
        preferences=next;loadStatus="loaded";error.clear();return true;
    }
    std::string SchedulePath()const{return (fs::u8path(options.root)/"workshop-schedule.json").u8string();}
    void LoadSchedule() {
        schedule.clear();scheduleEnabled=false;lastScheduleKey.clear();
        std::string text;
        if(!files.ReadBounded(SchedulePath(),65536,text))return;
        try {
            const auto doc=Json::parse(text);
            if(!doc.is_object()||doc.value("version",0)!=1||!doc.contains("enabled")||!doc["enabled"].is_boolean()||
                !doc.contains("entries")||!doc["entries"].is_array()||doc["entries"].size()>64)return;
            std::vector<ScheduleEntry> loaded;
            std::set<std::string> times;
            for(const auto& value:doc["entries"]) {
                if(!value.is_object()||!value.contains("time")||!value["time"].is_string()||
                    !value.contains("id")||!value["id"].is_string())return;
                const auto time=value["time"].get<std::string>(),id=value["id"].get<std::string>();
                if(!ValidScheduleTime(time)||!ui::ValidWallpaperId(id)||!times.insert(time).second)return;
                loaded.push_back({time,id});
            }
            std::sort(loaded.begin(),loaded.end(),[](const auto& a,const auto& b){return a.time<b.time;});
            schedule=std::move(loaded);
            scheduleEnabled=doc["enabled"].get<bool>();
        }catch(...){schedule.clear();scheduleEnabled=false;}
    }
    bool SaveSchedule() {
        if(!writable){error="WALLPAPER_SAVE_FAILED";return false;}
        Json entries=Json::array();
        for(const auto& entry:schedule)entries.push_back({{"time",entry.time},{"id",entry.id}});
        const auto text=Json{{"version",1},{"enabled",scheduleEnabled},{"entries",entries}}.dump();
        const auto path=SchedulePath(),temporary=path+".tmp";
        if(!files.Write(temporary,text)||!files.Rename(temporary,path)){error="WALLPAPER_SAVE_FAILED";return false;}
        return true;
    }
    void ApplyScheduleEntry(const ScheduleEntry& entry) {
        const auto linked=workshop.projects.find(entry.id);
        if(linked==workshop.projects.end()||!linked->second.Available()){
            diag::Log("wallpaper","schedule missing "+entry.time+" "+entry.id);return;
        }
        // A scheduled entry belongs to Wallpaper Engine even when it is a
        // video: stop Lume's own players and forget their display preferences
        // so the two wallpaper layers never cover each other.
        auto updated=preferences;
        if(!updated.displays.empty()){
            updated.displays.clear();
            Save(updated);
        }
        for(const auto id:controller->ActiveDisplays())controller->Stop(id);
        pendingApplyTargets.clear();
        errors.clear();automaticPause.clear();parked.clear();healthySince.clear();
        std::string failure;
        if(!net::OpenInWallpaperEngine(linked->second,failure))error=failure;
        ReleaseMedia();
        diag::Log("wallpaper","schedule applied "+entry.time+" "+entry.id+(failure.empty()?"":" failed "+failure));
    }
    std::string PlaylistPath()const{return (fs::u8path(options.root)/"workshop-playlist.json").u8string();}
    std::string SavedPlaylistsPath()const{return (fs::u8path(options.root)/"workshop-playlists.json").u8string();}
    static bool SamePath(const fs::path& left,const fs::path& right) {
        std::error_code ec;
        if(fs::exists(left,ec)&&fs::exists(right,ec)) {
            ec.clear();
            if(fs::equivalent(left,right,ec)&&!ec)return true;
        }
        const auto normalize=[](fs::path value){
            auto text=value.lexically_normal().generic_u8string();
            for(auto& ch:text)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return text;
        };
        return normalize(left)==normalize(right);
    }
    bool IsKnownPlaylistId(const std::string& id) const {
        if(id.empty()||id.size()>96)return false;
        if(library.Find(id))return true;
        if(workshop.projects.count(id))return true;
        return id.rfind("we-",0)==0&&ui::ValidWallpaperId(id);
    }
    std::string PlaylistIdFromPath(const fs::path& path) const {
        const auto text=path.generic_u8string();
        if(text.rfind("lume:",0)==0) {
            const auto id=text.substr(5);
            if(IsKnownPlaylistId(id))return id;
        }
        if(const auto workshopId=WorkshopIdFromPath(path);!workshopId.empty())return workshopId;
        for(const auto& entry:library.Items()) {
            if(SamePath(fs::u8path(entry.localPath),path))return entry.item.id;
        }
        if(IsKnownPlaylistId(text))return text;
        return {};
    }
    std::vector<std::string> PlaylistIds(const SavedPlaylist& loaded) const {
        std::vector<std::string> ids;
        if(!loaded.ids.empty()) {
            for(const auto& id:loaded.ids) {
                if(ids.size()>=64)break;
                if(!IsKnownPlaylistId(id))continue;
                if(std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);
            }
            return ids;
        }
        for(const auto& path:loaded.items) {
            if(ids.size()>=64)break;
            const auto id=PlaylistIdFromPath(path);
            if(id.empty())continue;
            if(std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);
        }
        return ids;
    }
    void LoadSavedPlaylists() {
        savedPlaylists.clear();
        std::string text;
        if(!files.ReadBounded(SavedPlaylistsPath(),262144,text))return;
        try {
            const auto doc=Json::parse(text);
            if(!doc.is_array())return;
            for(const auto& item:doc) {
                auto saved=ParseSavedPlaylist(item);
                if(saved.name.empty()||saved.name.size()>128||savedPlaylists.size()>=128)continue;
                if(std::any_of(savedPlaylists.begin(),savedPlaylists.end(),
                    [&](const auto& entry){return entry.name==saved.name;}))continue;
                savedPlaylists.push_back(std::move(saved));
            }
        }catch(...){savedPlaylists.clear();}
    }
    const SavedPlaylist* FindSavedPlaylist(const std::string& name) const {
        for(const auto& entry:savedPlaylists)if(entry.name==name)return &entry;
        return nullptr;
    }
    bool CommitSavedPlaylists(std::vector<SavedPlaylist> next) {
        if(!writable||next.size()>128)return false;
        Json rows=Json::array();
        for(const auto& saved:next)rows.push_back(SavedPlaylistJson(saved));
        const auto path=SavedPlaylistsPath(),temporary=path+".tmp";
        const auto text=rows.dump();
        if(text.size()>262144||!files.Write(temporary,text)||!files.Rename(temporary,path))return false;
        savedPlaylists=std::move(next);
        RefreshSavedPlaylists();
        return true;
    }
    void UpdatePlaylistHotkeys() {
        if(options.verification)return;
        for(const auto& entry:playlistHotkeys)UnregisterHotKey(nullptr,entry.first);
        playlistHotkeys.clear();
        int id=0x4C00;
        for(const auto& saved:savedPlaylists) {
            UINT modifiers=0,key=0;
            if(saved.name.empty()||!HotkeyParts(saved.keys,modifiers,key))continue;
            if(RegisterHotKey(nullptr,id,modifiers|MOD_NOREPEAT,key))playlistHotkeys[id]=saved.name;
            else diag::Log("wallpaper","playlist hotkey unavailable "+saved.name);
            if(++id>=0x4CFF)break;
        }
    }
    bool WritePlaylist(const PlaylistSettings& optionsToSave,bool enabled) {
        if(!writable){error="WALLPAPER_SAVE_FAILED";return false;}
        Json items=Json::array();
        for(const auto& id:playlist)items.push_back(id);
        Json doc={{"items",items},{"durations",playlistDurations},{"name",playlistName},
            {"settings",optionsToSave.Serialize()},{"enabled",enabled}};
        // A daily rotation can span many app launches. Keep its place locally,
        // separate from the saved list shared by explicit loads.
        if(optionsToSave.mode=="daily"&&!playlist.empty()&&(playlistIndex>=0||enabled)){
            const auto& current=playlist[playlistIndex<0?0:playlistIndex];
            doc["current"]=current;
            if(enabled){
                const bool retain=playlistEnabled&&playlistIndex>=0&&playlistSettings.mode=="daily"&&
                    optionsToSave.time==playlistSettings.time&&dailySwitchAt>0;
                doc["dailySwitchAt"]=retain?dailySwitchAt:NextDailySwitch(optionsToSave.time);
            }
            if(optionsToSave.order=="shuffle"&&playlistSettings.order=="shuffle")
                doc["played"]=playlistPlayed;
        }
        const auto text=doc.dump();
        const auto path=PlaylistPath(),temporary=path+".tmp";
        if(!files.Write(temporary,text)||!files.Rename(temporary,path)){error="WALLPAPER_SAVE_FAILED";return false;}
        return true;
    }
    bool SavePlaylist() {return WritePlaylist(playlistSettings,playlistEnabled);}
    void LoadPlaylist() {
        playlist.clear();playlistName="Lume";playlistSettings={};playlistEnabled=false;
        playlistIndex=-1;playlistAppliedAt=0;
        std::string text;
        if(!files.ReadBounded(PlaylistPath(),131072,text))return;
        try {
            const auto doc=Json::parse(text);
            if(!doc.is_object())return;
            if(doc.contains("name")&&doc["name"].is_string())playlistName=doc["name"].get<std::string>();
            if(doc.contains("enabled")&&doc["enabled"].is_boolean())playlistEnabled=doc["enabled"].get<bool>();
            if(doc.contains("settings"))playlistSettings.Read(doc["settings"]);
            if(doc.contains("items")&&doc["items"].is_array()){
                for(const auto& item:doc["items"]){
                    if(!item.is_string()||playlist.size()>=64)continue;
                    const auto id=PlaylistIdFromPath(fs::u8path(item.get<std::string>()));
                    if(!id.empty()&&std::find(playlist.begin(),playlist.end(),id)==playlist.end())playlist.push_back(id);
                }
            }
            playlistDurations=ReadDurations(doc,playlist);
            if(playlistSettings.mode=="daily"&&doc.contains("current")&&doc["current"].is_string()){
                const auto found=std::find(playlist.begin(),playlist.end(),doc["current"].get<std::string>());
                if(found==playlist.end())return;
                playlistIndex=static_cast<int>(found-playlist.begin());
                playlistAppliedAt=GetTickCount64();
                dailySwitchAt=NextDailySwitch(playlistSettings.time);
                if(doc.contains("dailySwitchAt")&&doc["dailySwitchAt"].is_number_integer()&&
                    doc["dailySwitchAt"]>0&&doc["dailySwitchAt"]<=WallTimeMs())dailySwitchAt=WallTimeMs();
                if(playlistSettings.order=="shuffle"){
                    playlistPlayed.insert(*found);
                    if(doc.contains("played")&&doc["played"].is_array()){
                        for(const auto& id:playlist)if(std::find(doc["played"].begin(),doc["played"].end(),id)!=doc["played"].end())
                            playlistPlayed.insert(id);
                    }
                }
            }
        }catch(...){playlist.clear();playlistEnabled=false;ResetPlaylistPosition();}
    }
    void ApplyPlaylistItem(const std::string& id) {
        if(const auto local=library.Find(id)) {
            std::error_code ec;
            if(!fs::is_regular_file(fs::u8path(local->localPath),ec)) {
                diag::Log("wallpaper","playlist missing "+id);return;
            }
            std::vector<std::uint64_t> targets;
            for(const auto& display:displays)targets.push_back(display.id);
            if(targets.empty()) {
                diag::Log("wallpaper","playlist no display "+id);return;
            }
            ApplyOnDisplays(id,targets);
            diag::Log("wallpaper","playlist applied "+id+(error.empty()?"":" failed "+error));
            ReleaseMedia();
            return;
        }
        const auto linked=workshop.projects.find(id);
        if(linked==workshop.projects.end()||!linked->second.Available()){
            diag::Log("wallpaper","playlist missing "+id);return;
        }
        auto updated=preferences;
        if(!updated.displays.empty()){
            updated.displays.clear();
            Save(updated);
        }
        for(const auto active:controller->ActiveDisplays())controller->Stop(active);
        pendingApplyTargets.clear();
        errors.clear();automaticPause.clear();parked.clear();healthySince.clear();
        std::string failure;
        if(!net::OpenInWallpaperEngine(linked->second,failure))error=failure;
        ReleaseMedia();
        diag::Log("wallpaper","playlist applied "+id+(failure.empty()?"":" failed "+failure));
    }
    ULONGLONG PlaylistRemaining(ULONGLONG now) const {
        if(playlistIndex<0)return 0;
        if(playlistSettings.mode=="daily"){
            if(!playlistEnabled)return 0;
            return std::clamp<std::int64_t>(dailySwitchAt-WallTimeMs(),0,93600000);
        }
        const auto custom=playlistDurations.find(playlist[playlistIndex]);
        const auto duration=60000ULL*(custom==playlistDurations.end()?playlistSettings.delay:custom->second);
        const auto elapsed=playlistEnabled?now-playlistAppliedAt:playlistPausedElapsed;
        return elapsed>=duration?0:duration-elapsed;
    }
    void ResetPlaylistPosition() {
        playlistHistory.clear();playlistPlayed.clear();
        dailySwitchAt=0;
        playlistIndex=-1;playlistAppliedAt=0;playlistPausedElapsed=0;
    }
    void SelectPlaylist(const SavedPlaylist& saved,std::vector<std::string> ids) {
        ResetPlaylistPosition();
        playlist=std::move(ids);
        playlistName=saved.name;
        playlistSettings=saved.settings;
        playlistDurations.clear();
        for(const auto& id:playlist){
            const auto entry=saved.durations.find(id);
            if(entry!=saved.durations.end())playlistDurations.insert(*entry);
        }
    }
    void StepPlaylist(bool previous=false) {
        const auto count=static_cast<int>(playlist.size());
        if(!count){error="WALLPAPER_PLAYLIST_EMPTY";return;}
        if(playlistIndex<0)playlistIndex=previous?count-1:0;
        else if(previous){
            int target=(playlistIndex+count-1)%count;
            while(playlistSettings.order!="sorted"&&!playlistHistory.empty()){
                const auto found=std::find(playlist.begin(),playlist.end(),playlistHistory.back());
                playlistHistory.pop_back();
                if(found!=playlist.end()&&found!=playlist.begin()+playlistIndex){
                    target=static_cast<int>(found-playlist.begin());break;
                }
            }
            playlistIndex=target;
        }else if(playlistSettings.order!="sorted"&&count>1){
            if(playlistHistory.size()>=64)playlistHistory.erase(playlistHistory.begin());
            playlistHistory.push_back(playlist[playlistIndex]);
            static std::mt19937 random{static_cast<unsigned>(GetTickCount())};
            std::vector<int> candidates;
            for(int i=0;i<count;++i)if(i!=playlistIndex&&!playlistPlayed.count(playlist[i]))candidates.push_back(i);
            if(candidates.empty()){
                playlistPlayed.clear();
                for(int i=0;i<count;++i)if(i!=playlistIndex)candidates.push_back(i);
            }
            playlistIndex=candidates[std::uniform_int_distribution<int>(0,static_cast<int>(candidates.size())-1)(random)];
        }else playlistIndex=(playlistIndex+1)%count;
        if(playlistSettings.order=="shuffle")playlistPlayed.insert(playlist[playlistIndex]);
        playlistPausedElapsed=0;
        playlistAppliedAt=GetTickCount64();
        if(playlistSettings.mode=="daily")dailySwitchAt=NextDailySwitch(playlistSettings.time);
        if(!options.verification)ApplyPlaylistItem(playlist[playlistIndex]);
    }
    void SetPlaylistEnabled(bool enabled,bool resetTimer=false) {
        const auto now=GetTickCount64();
        if(playlistIndex>=0){
            if(resetTimer){
                playlistAppliedAt=now;
                playlistPausedElapsed=0;
            }else if(enabled!=playlistEnabled){
                if(enabled)playlistAppliedAt=now-playlistPausedElapsed;
                else playlistPausedElapsed=now-playlistAppliedAt;
            }
            if(enabled&&playlistSettings.mode=="daily"&&(resetTimer||!playlistEnabled))
                dailySwitchAt=NextDailySwitch(playlistSettings.time);
        }
        playlistEnabled=enabled;
        if(enabled&&playlistIndex<0&&!playlist.empty())StepPlaylist();
    }
    void ConfigurePlaylist(const ui::WallpaperPageCommand& command) {
        if(command.name!=playlistName){error="WALLPAPER_PLAYLIST_CHANGED";return;}
        const PlaylistSettings settings{command.number,command.order,command.mode,command.time,command.flag};
        if(!WritePlaylist(settings,command.flag))return;
        // Update just the named list's settings. Unsaved edits and hotkeys stay separate.
        if(FindSavedPlaylist(playlistName)){
            auto next=savedPlaylists;
            for(auto& entry:next)if(entry.name==playlistName)entry.settings=settings;
            if(!CommitSavedPlaylists(std::move(next))){
                SavePlaylist();
                error="WALLPAPER_SAVE_FAILED";
                return;
            }
        }
        const bool reset=settings.mode!=playlistSettings.mode||(settings.mode=="daily"
            ?settings.time!=playlistSettings.time
            :settings.delay!=playlistSettings.delay&&playlistIndex>=0&&!playlistDurations.count(playlist[playlistIndex]));
        if(settings.order!=playlistSettings.order){
            playlistHistory.clear();playlistPlayed.clear();
            if(playlistIndex>=0&&settings.order=="shuffle")playlistPlayed.insert(playlist[playlistIndex]);
        }
        playlistSettings=settings;
        SetPlaylistEnabled(command.flag,reset);
    }
    void ActivatePlaylist(const std::string& name) {
        const auto* loaded=FindSavedPlaylist(name);
        if(!loaded){error="WALLPAPER_SAVED_PLAYLIST_MISSING";Publish();return;}
        auto ids=PlaylistIds(*loaded);
        if(ids.empty()){error="WALLPAPER_PLAYLIST_EMPTY";Publish();return;}
        const bool same=playlistName==name&&playlist==ids;
        const int previous=same?playlistIndex:-1;
        auto played=std::move(playlistPlayed);
        auto history=std::move(playlistHistory);
        SelectPlaylist(*loaded,std::move(ids));
        playlistIndex=previous;
        if(same){
            playlistPlayed=std::move(played);
            playlistHistory=std::move(history);
        }
        playlistEnabled=loaded->settings.autoPlay;
        StepPlaylist();
        SavePlaylist();Publish();
    }
    void RefreshSavedPlaylists() {
        Json rows=Json::array();
        for(const auto& entry:savedPlaylists){
            Json keys=Json::array();
            for(const int key:entry.keys)keys.push_back(key);
            const auto count=entry.ids.empty()?entry.items.size():entry.ids.size();
            rows.push_back({{"name",entry.name},{"count",count},
                {"delay",entry.settings.delay},{"order",entry.settings.order},{"keys",std::move(keys)}});
        }
        playlistSaved=std::move(rows);
        UpdatePlaylistHotkeys();
    }
    void Control(const ui::WallpaperPageCommand& command) {
        error.clear();
        if(command.action==Action::PauseFullscreen) {
            auto next=preferences;next.pauseFullscreen=command.flag;Save(next);Poll();return;
        }
        if(command.action==Action::StopAll) {
            pendingApplyTargets.clear();
            auto next=preferences;next.displays.clear();
            if(Save(next)){for(auto id:controller->ActiveDisplays())controller->Stop(id);errors.clear();automaticPause.clear();parked.clear();healthySince.clear();ReleaseMedia();RestoreSystemWallpaper();}
            Publish();return;
        }
        const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==command.display;});
        if(display==displays.end()){error="WALLPAPER_DISPLAY_MISSING";Publish();return;}
        if(command.action==Action::Stop) {
            pendingApplyTargets.erase(std::remove(pendingApplyTargets.begin(),pendingApplyTargets.end(),
                command.display),pendingApplyTargets.end());
        }
        auto next=preferences;
        auto pref=std::find_if(next.displays.begin(),next.displays.end(),[&](const auto& p){return p.display==command.display;});
        if(command.action==Action::Apply) {
            // Scene and web projects run on Wallpaper Engine's own renderer.
            // Hand them over instead of letting Lume's player treat them as video.
            if(const auto linked=workshop.projects.find(command.id);
                linked!=workshop.projects.end()&&!linked->second.Video()) {
                const auto previous=preferences;
                auto updated=previous;
                auto own=std::find_if(updated.displays.begin(),updated.displays.end(),
                    [&](const auto& p){return p.display==command.display;});
                const bool hadPreference=own!=updated.displays.end();
                if(hadPreference) {
                    updated.displays.erase(own);
                    if(!Save(updated)){Publish();return;}
                }
                std::string failure;
                if(!net::OpenInWallpaperEngine(linked->second,failure)) {
                    error=failure;
                    if(hadPreference)Save(previous);
                    Publish();return;
                }
                // Wallpaper Engine now owns the desktop layer on this display.
                // Release Lume's own player so the two do not cover each other.
                controller->Stop(command.display);
                errors.erase(command.display);automaticPause.erase(command.display);
                parked.erase(command.display);healthySince.erase(command.display);
                ReleaseMedia();Publish();return;
            }
            // The feature is off: report it instead of taking the desktop
            // layer from whatever wallpaper tool the user actually runs.
            if(!playWallpaper){error="WALLPAPER_DISABLED";Publish();return;}
            if(!workshop.projects.count(command.id)&&!library.Find(command.id)){error="WALLPAPER_LIBRARY_NOT_FOUND";Publish();return;}
            const bool hadPrevious=pref!=next.displays.end();
            const auto previousFailure=errors[command.display];
            if(pref==next.displays.end()){next.displays.push_back({command.display,command.id,false,0,true});pref=next.displays.end()-1;}
            else {pref->wallpaperId=command.id;pref->paused=false;}
            if(!StartPlayback(*pref)){
                error=errors[command.display];
                // A rejected candidate can leave the previous media restored
                // and verified by Start. Report that application failure at
                // page level without labelling the retained wallpaper failed.
                if(hadPrevious&&controller->IsRunning(command.display))errors[command.display]=previousFailure;
                ReleaseMedia();Publish();return;
            }
            if(!Save(next)) {
                controller->Stop(command.display);
                for(const auto& previous:preferences.displays)if(previous.display==command.display)StartPlayback(previous);
            }
        } else if(pref==next.displays.end()){error="WALLPAPER_NOT_PLAYING";}
        else if(command.action==Action::Stop) {
            next.displays.erase(pref);
            if(Save(next)){controller->Stop(command.display);errors.erase(command.display);automaticPause.erase(command.display);parked.erase(command.display);healthySince.erase(command.display);RestoreSystemWallpaper(command.display);}
        } else {
            const auto original=*pref;bool applied=false;
            const bool idle=parked.count(command.display)!=0;
            if(command.action==Action::Pause){pref->paused=true;applied=idle||controller->Command(command.display,lume::wallpaper::MpvCommand::Pause);}
            else if(command.action==Action::Resume){pref->paused=false;applied=idle||controller->Command(command.display,lume::wallpaper::MpvCommand::Resume);}
            else if(command.action==Action::Fit){pref->cover=command.flag;applied=idle||controller->SetFit(command.display,command.flag);}
            else if(command.action==Action::Volume){pref->volume=command.volume;applied=idle||controller->SetVolume(command.display,command.volume);}
            if(!applied)error=controller->LastError();
            else if(!Save(next)) {
                controller->SetFit(original.display,original.cover);controller->SetVolume(original.display,original.volume);
                controller->Command(original.display,(original.paused||automaticPause.count(original.display))?
                    lume::wallpaper::MpvCommand::Pause:lume::wallpaper::MpvCommand::Resume);
            }else if(command.action==Action::Pause||command.action==Action::Resume)automaticPause.erase(command.display);
            else if(command.action==Action::Fit&&!idle)ApplySignInStill(*pref);
        }
        ResetRecovery(command.display,GetTickCount64());
        ReleaseMedia();Publish();
    }
    void ApplyOnDisplays(const std::string& id,const std::vector<std::uint64_t>& targets,bool cancelDownload=false) {
        std::string failure;
        for(const auto display:targets) {
            if(stopping||(cancelDownload&&cancel))break;
            ui::WallpaperPageCommand command;command.action=Action::Apply;command.id=id;command.display=display;
            Control(command);
            if(!error.empty()&&failure.empty())failure=error;
        }
        if(!failure.empty()){error=failure;Publish();}
    }
    void RequestApply(const ui::WallpaperPageCommand& command) {
        if(!writable){error="WALLPAPER_SAVE_FAILED";Publish();return;}
        std::vector<std::uint64_t> targets;
        for(const auto& display:displays) {
            if(command.action==Action::ApplyAll||display.id==command.display)targets.push_back(display.id);
        }
        if(targets.empty()){error="WALLPAPER_DISPLAY_MISSING";Publish();return;}
        std::error_code fileError;
        const auto stored=library.Find(command.id);
        if((!stored&&workshop.projects.count(command.id))||(stored&&fs::is_regular_file(fs::u8path(stored->localPath),fileError))) {
            for(const auto display:targets)pendingApplyTargets.erase(std::remove(
                pendingApplyTargets.begin(),pendingApplyTargets.end(),display),pendingApplyTargets.end());
            ApplyOnDisplays(command.id,targets);
        }else Download(command.id,std::move(targets));
    }
    bool EnsureCatalog() {
        if(catalogChecked)return false;
        catalogChecked=true;
        lume::wallpaper::CatalogCache cache(options.root);
        const auto cached=cache.Load();
        if(!cached.ok){catalogError=cached.error;return false;}
        if(!cached.found)return false;
        const bool images=cache.HasImageCatalog(),videos=cache.HasVideoCatalog();
        catalog=std::make_shared<Catalog>(Catalog{std::move(cache).TakeItems(),{},images,videos});
        catalogDirty=true;catalogStatus="ready";catalogError="WALLPAPER_CATALOG_CACHED";
        return true;
    }
    void AcceptCatalog(lume::wallpaper::CatalogResult result,bool loading=false) {
        const bool imageCatalogKnown=catalog->imageCatalogLoaded;
        const bool videoCatalogKnown=catalog->videoCatalogLoaded;
        catalogError=result.error;
        if(result.imageCatalogLoaded||result.videoCatalogLoaded) {
            auto merged=std::move(result.items);
            for(const auto& previous:catalog->items) {
                const bool replaced=previous.kind==lume::wallpaper::MediaKind::Image?
                    result.imageCatalogLoaded:result.videoCatalogLoaded;
                if(!replaced)merged.push_back(previous);
            }
            std::set<std::string> names;
            bool valid=merged.size()<=lume::wallpaper::kMaxLibraryItems;
            for(const auto& item:merged) {
                auto id=item.id;
                std::transform(id.begin(),id.end(),id.begin(),[](unsigned char c){
                    return static_cast<char>(std::tolower(c));
                });
                if(!names.insert(id).second){valid=false;break;}
            }
            if(!valid) {
                catalogError="WALLPAPER_CATALOG_CONFLICT";
                catalogStatus=loading?"loading":(imageCatalogKnown||videoCatalogKnown)?"ready":"failed";Publish();return;
            }
            catalog=std::make_shared<Catalog>(Catalog{std::move(merged),{},
                imageCatalogKnown||result.imageCatalogLoaded,videoCatalogKnown||result.videoCatalogLoaded});
            // The actor already merged both collections. No second long-lived
            // cache or copy for the save operation is needed.
            const auto saved=lume::wallpaper::CatalogCache(options.root).Save(*catalog);
            if(!saved.ok)catalogError="WALLPAPER_CATALOG_CACHE_SAVE:"+saved.error;
            catalogDirty=true;catalogStatus=loading?"loading":"ready";
        }else {
            catalogStatus=(imageCatalogKnown||videoCatalogKnown)?"ready":"failed";
            if(imageCatalogKnown||videoCatalogKnown)catalogError="WALLPAPER_CATALOG_OFFLINE:"+result.error;
        }
        Publish();
    }
    void Refresh(bool videoOnly=false) {
        if(networkBusy){error="WALLPAPER_BUSY";Publish();return;}
        if(network.joinable())network.join();
        // A previous first-run image fetch may have been interrupted. Preserve
        // the lightweight path only when that collection is already complete.
        // Idle pages ask for Refresh on their first visit. Present the disk
        // cache while fetching just videos, as on a warm start. Subsequent
        // explicit refreshes still request both collections.
        const bool restored=EnsureCatalog();
        videoOnly=(videoOnly||restored)&&catalog->imageCatalogLoaded;
        networkBusy=true;cancel=false;catalogStatus="loading";catalogError.clear();Publish();
        network=std::thread([this,videoOnly] {
            net::CatalogFetchOptions fetchOptions;
            fetchOptions.videoOnly=videoOnly;
            auto result=net::FetchCatalog(cancel,fetchOptions,[this](const auto& videos) {
                // New installs can preview videos while image metadata is
                // still loading. Do not join the network worker at this point.
                Complete([this,videos]{AcceptCatalog(videos,true);});
            });
            Complete([this,result=std::move(result)]()mutable {
                if(network.joinable())network.join();
                networkBusy=false;AcceptCatalog(std::move(result));
            });
        });
    }
    void Download(const std::string& id,std::vector<std::uint64_t> applyTargets={}) {
        if(networkBusy){error="WALLPAPER_BUSY";Publish();return;}
        EnsureCatalog();
        const auto selected=std::find_if(catalog->items.begin(),catalog->items.end(),[&](const auto& i){return i.id==id;});
        if(selected==catalog->items.end()){error="WALLPAPER_CATALOG_NOT_FOUND";Publish();return;}
        std::error_code fileError;
        const auto stored=library.Find(id);
        if(stored&&fs::is_regular_file(fs::u8path(stored->localPath),fileError)){Publish();return;}
        const auto item=*selected;
        if(network.joinable())network.join();
        networkBusy=true;cancel=false;pendingApplyTargets=std::move(applyTargets);
        const auto generation=++downloadGeneration;
        download={{"id",id},{"status","running"},{"received",0},{"total",item.sizeBytes},{"error",""}};Publish();
        if (options.authorizeDownload) {
            auto source=item.mediaUrl;
            constexpr std::string_view cos="https://lume-12345-1444884137.cos.ap-nanjing.myqcloud.com";
            if(source.compare(0,cos.size(),cos)==0)source.replace(0,cos.size(),"https://static.lumedesktop.com");
            { std::lock_guard<std::mutex> lock(snapshotMutex); pendingAdmissions.push_back({id,std::move(source),generation}); }
            Publish();return;
        }
        if (!options.verification) {
            networkBusy=false;pendingApplyTargets.clear();download["status"]="failed";
            download["error"]="WALLPAPER_DOWNLOAD_AUTHORIZATION";Publish();return;
        }
        StartDownload(item,generation);
    }
    void StartDownload(lume::wallpaper::CatalogItem item,std::uint64_t generation) {
        network=std::thread([this,item,generation] {
            net::DownloadOptions setup;setup.protectedWriter=net::MakeProtectedWriterFactory(options.root);
            ULONGLONG last=0;
            const auto destination=(fs::u8path(options.root)/"media"/(item.id+".apk")).u8string();
            auto result=net::Download(item,destination,cancel,[this,&last,generation](const net::DownloadProgress& progress){
                const auto now=GetTickCount64();if(now-last<500&&progress.receivedBytes!=progress.totalBytes)return;last=now;
                Enqueue([this,progress,generation]{
                    if(generation!=downloadGeneration||download["status"]!="running")return;
                    download["received"]=progress.receivedBytes;download["total"]=progress.totalBytes;PublishProgress();
                });
            },setup);
            Complete([this,item,result=std::move(result)] {
                if(network.joinable())network.join();
                networkBusy=false;download["received"]=result.receivedBytes;
                const auto applyTargets=std::move(pendingApplyTargets);pendingApplyTargets.clear();
                download["status"]=result.ok?"complete":result.cancelled?"cancelled":"failed";download["error"]=result.error;
                if(result.ok) {
                    const auto registered=library.RegisterDownload(item,result.path);
                    if(!registered.ok){download["status"]="failed";download["error"]=registered.error;}
                    else {
                        catalogDirty=true;libraryDirty=true;
                        if(options.downloadCompleted && !options.authorizeDownload) {
                            auto source=item.mediaUrl;
                            constexpr std::string_view cos="https://lume-12345-1444884137.cos.ap-nanjing.myqcloud.com";
                            if(source.compare(0,cos.size(),cos)==0)
                                source.replace(0,cos.size(),"https://static.lumedesktop.com");
                            std::lock_guard<std::mutex> lock(snapshotMutex);
                            pendingDownloadRecords.emplace_back(item.id,std::move(source));
                        }
                        if(!cancel&&!applyTargets.empty())ApplyOnDisplays(item.id,applyTargets,true);
                    }
                }
                Publish();
            });
        });
    }
    void ImportFiles(std::vector<std::string> imported,std::uint64_t requestCancellation) {
        if (imported.empty()) return;
        if (networkBusy) { error="WALLPAPER_BUSY"; Publish(); return; }
        if (network.joinable()) network.join();
        networkBusy=true; cancel=false; error.clear(); Publish();
        network=std::thread([this,imported=std::move(imported),requestCancellation] {
            lume::wallpaper::Library isolated(options.root);
            std::string failure;
            const auto remember=[&](const std::string& value){if(failure.empty())failure=value;};
            const auto cancelled=[&]{
                if(stopping||cancel||requestCancellation!=importCancellation) {
                    cancel=true;remember("WALLPAPER_CANCELLED");return true;
                }
                return false;
            };
            if (!cancelled()) {
                const auto loaded=isolated.Load();
                if (!loaded.ok) remember(loaded.error);
                std::set<std::wstring,ImportPathLess> seen;
                std::size_t importedCount=0;
                for (const auto& path:imported) {
                    if (!loaded.ok||cancelled()) break;
                    try {
                        if(path.empty()||path.find('\0')!=std::string::npos) {
                            remember("WALLPAPER_IMPORT_PATH");continue;
                        }
                        const auto source=fs::absolute(fs::u8path(path)).lexically_normal().make_preferred();
                        if(source.native().size()>32767){remember("WALLPAPER_IMPORT_PATH");continue;}
                        if(!seen.insert(source.native()).second)continue;
                        if(importedCount>=MaxImportFiles){remember("WALLPAPER_IMPORT_LIMIT");break;}
                        if(cancelled())break;
                        const auto result=isolated.ImportLocal(source.u8string(),&cancel);
                        if(result.ok)++importedCount;
                        else {
                            remember(result.error);
                            if(result.error=="WALLPAPER_CANCELLED")break;
                        }
                    }catch(const std::exception&){remember("WALLPAPER_IMPORT_PATH");}
                }
            }
            Complete([this,failure=std::move(failure)] {
                if (network.joinable()) network.join();
                networkBusy=false;
                const auto refreshed=library.Load();
                error=!failure.empty()?failure:refreshed.ok?std::string{}:refreshed.error;
                if (refreshed.ok) {
                    catalogDirty=true;
                    libraryDirty=true;
                }
                Publish();
            });
        });
    }
    void Command(const ui::WallpaperPageCommand& command,const std::string& imported,
        std::uint64_t requestCancellation) {
        error.clear();
        switch(command.action) {
        case Action::Snapshot:EnsureCatalog();Publish(true);break;
        case Action::ScanWorkshop:RefreshWorkshop();Publish();break;
        case Action::ScheduleAdd: {
            if(!workshop.projects.count(command.id)){error="WALLPAPER_WORKSHOP_MISSING";Publish();break;}
            const auto existing=std::find_if(schedule.begin(),schedule.end(),
                [&](const auto& entry){return entry.time==command.time;});
            if(existing!=schedule.end())existing->id=command.id;
            else {
                if(schedule.size()>=64){error="WALLPAPER_SCHEDULE_LIMIT";Publish();break;}
                schedule.push_back({command.time,command.id});
            }
            std::sort(schedule.begin(),schedule.end(),[](const auto& a,const auto& b){return a.time<b.time;});
            SaveSchedule();Publish();break;
        }
        case Action::ScheduleRemove:
            schedule.erase(std::remove_if(schedule.begin(),schedule.end(),
                [&](const auto& entry){return entry.time==command.time;}),schedule.end());
            SaveSchedule();Publish();break;
        case Action::ScheduleEnabled:
            scheduleEnabled=command.flag;lastScheduleKey.clear();
            SaveSchedule();Publish();break;
        case Action::PlaylistInsert:
        case Action::PlaylistAdd: {
            const auto linked=workshop.projects.find(command.id);
            const auto local=library.Find(command.id);
            const bool workshopAvailable=linked!=workshop.projects.end()&&linked->second.Available();
            std::error_code ec;
            const bool localAvailable=local&&fs::is_regular_file(fs::u8path(local->localPath),ec);
            if(!workshopAvailable&&!localAvailable){
                error=local?"WALLPAPER_FILE_MISSING":
                    linked!=workshop.projects.end()?"WALLPAPER_WORKSHOP_MISSING":"WALLPAPER_LIBRARY_NOT_FOUND";
                Publish();break;
            }
            if(std::find(playlist.begin(),playlist.end(),command.id)==playlist.end()){
                if(playlist.size()>=64){error="WALLPAPER_PLAYLIST_LIMIT";Publish();break;}
                const int count=static_cast<int>(playlist.size());
                const int pos=command.action==Action::PlaylistInsert?std::clamp(command.index,0,count):count;
                playlist.insert(playlist.begin()+pos,command.id);
                if(playlistIndex>=pos)++playlistIndex;
            }
            SavePlaylist();Publish();break;
        }
        case Action::PlaylistRemove: {
            const auto found=std::find(playlist.begin(),playlist.end(),command.id);
            if(found!=playlist.end()){
                const int pos=static_cast<int>(found-playlist.begin());
                playlist.erase(found);
                playlistDurations.erase(command.id);playlistPlayed.erase(command.id);
                if(pos<playlistIndex)--playlistIndex;
                else if(pos==playlistIndex){
                    ResetPlaylistPosition();
                    if(playlistEnabled&&!playlist.empty()){
                        playlistIndex=pos%static_cast<int>(playlist.size());
                        playlistAppliedAt=GetTickCount64();
                        if(playlistSettings.mode=="daily")dailySwitchAt=NextDailySwitch(playlistSettings.time);
                        if(playlistSettings.order=="shuffle")playlistPlayed.insert(playlist[playlistIndex]);
                        if(!options.verification)ApplyPlaylistItem(playlist[playlistIndex]);
                    }
                }
            }
            SavePlaylist();Publish();break;
        }
        case Action::PlaylistMove: {
            const auto found=std::find(playlist.begin(),playlist.end(),command.id);
            if(found==playlist.end()){error="WALLPAPER_PLAYLIST_MISSING";Publish();break;}
            const auto current=playlistIndex>=0?playlist[playlistIndex]:std::string{};
            playlist.erase(found);
            const auto position=std::clamp(command.index,0,static_cast<int>(playlist.size()));
            playlist.insert(playlist.begin()+position,command.id);
            if(!current.empty())playlistIndex=static_cast<int>(std::find(playlist.begin(),playlist.end(),current)-playlist.begin());
            SavePlaylist();Publish();break;
        }
        case Action::PlaylistClear:
            playlist.clear();playlistDurations.clear();ResetPlaylistPosition();
            SavePlaylist();Publish();break;
        case Action::PlaylistDuration:
            if(std::find(playlist.begin(),playlist.end(),command.id)==playlist.end()){
                error="WALLPAPER_PLAYLIST_MISSING";Publish();break;
            }
            if(command.number==0)playlistDurations.erase(command.id);
            else playlistDurations[command.id]=std::clamp(command.number,1,1440);
            SavePlaylist();Publish();break;
        case Action::PlaylistPrevious:
        case Action::PlaylistNext:
            if(playlist.empty()){error="WALLPAPER_PLAYLIST_EMPTY";Publish();break;}
            StepPlaylist(command.action==Action::PlaylistPrevious);
            SavePlaylist();Publish();break;
        case Action::PlaylistDelay:
            playlistSettings.delay=std::clamp(command.number,1,1440);
            SavePlaylist();Publish();break;
        case Action::PlaylistOrder:
            playlistSettings.order=command.order;playlistHistory.clear();playlistPlayed.clear();
            SavePlaylist();Publish();break;
        case Action::PlaylistConfig:
            ConfigurePlaylist(command);Publish();break;
        case Action::PlaylistEnabled:
            SetPlaylistEnabled(command.flag);
            SavePlaylist();Publish();break;
        case Action::PlaylistNew: {
            if(FindSavedPlaylist(command.name)){error="WALLPAPER_PLAYLIST_EXISTS";Publish();break;}
            SavedPlaylist created;
            created.name=command.name;
            auto next=savedPlaylists;
            next.push_back(created);
            if(!CommitSavedPlaylists(std::move(next)))error="WALLPAPER_SAVE_FAILED";
            else {
                SelectPlaylist(created,{});
                playlistEnabled=false;
                SavePlaylist();
            }
            Publish();break;
        }
        case Action::PlaylistLoad: {
            const auto* loaded=FindSavedPlaylist(command.name);
            if(!loaded){error="WALLPAPER_SAVED_PLAYLIST_MISSING";Publish();break;}
            SelectPlaylist(*loaded,PlaylistIds(*loaded));
            playlistEnabled=loaded->settings.autoPlay&&!playlist.empty();
            SavePlaylist();Publish();break;
        }
        case Action::PlaylistSave: {
            SavedPlaylist outgoing;
            outgoing.name=command.name;outgoing.settings=playlistSettings;
            outgoing.keys=ParsePlaylistKeys(command.keys);
            outgoing.ids=playlist;outgoing.durations=playlistDurations;
            auto next=savedPlaylists;
            const auto found=std::find_if(next.begin(),next.end(),
                [&](const auto& entry){return entry.name==command.name;});
            if(found==next.end())next.push_back(std::move(outgoing));
            else *found=std::move(outgoing);
            if(!CommitSavedPlaylists(std::move(next)))error="WALLPAPER_SAVE_FAILED";
            else {
                playlistName=command.name;
                SavePlaylist();
            }
            Publish();break;
        }
        case Action::PlaylistSaved:
            Publish();break;
        case Action::PlaylistDelete: {
            auto next=savedPlaylists;
            const auto found=std::find_if(next.begin(),next.end(),
                [&](const auto& entry){return entry.name==command.name;});
            if(found==next.end())error="WALLPAPER_SAVED_PLAYLIST_MISSING";
            else {
                next.erase(found);
                if(!CommitSavedPlaylists(std::move(next)))error="WALLPAPER_SAVE_FAILED";
            }
            Publish();break;
        }
        case Action::Refresh:Refresh();break;
        case Action::RefreshVideos:Refresh(true);break;
        case Action::Download:Download(command.id);break;
        case Action::Apply:case Action::ApplyAll:RequestApply(command);break;
        case Action::Like: {
            EnsureCatalog();
            const auto stored=library.Find(command.id);
            const bool known=(stored&&!stored->imported)||
                std::any_of(catalog->items.begin(),catalog->items.end(),[&](const auto& item){return item.id==command.id;});
            if(!known){error="WALLPAPER_CATALOG_NOT_FOUND";Publish();break;}
            error="WALLPAPER_AUTH_REQUIRED";
            Publish();break;
        }
        case Action::Stats:case Action::EndStats:break;
        case Action::Cancel:cancel=true;pendingApplyTargets.clear();Publish();break;
        case Action::Import: {
            if(imported.empty())break;
            ImportFiles({imported},requestCancellation);
            break;
        }
        case Action::Preview: {
            previewId=command.id;
            if(const auto entry=library.Find(command.id);entry&&entry->protectedMedia) {
                const auto result=ResolveProtected(*entry);if(!result.ok)error=result.error;
            }else if(!entry){
                const auto linked=workshop.projects.find(command.id);
                if(linked!=workshop.projects.end()&&linked->second.Video()&&!mediaUrls.count(command.id)){
                    auto url=media.Register(command.id,linked->second.Source(false));
                    if(url.empty())error=linked->second.Available()?"WALLPAPER_WORKSHOP_PREVIEW":"WALLPAPER_WORKSHOP_MISSING";
                    else mediaUrls[command.id]=std::move(url);
                    libraryDirty=true;
                }
            }
            ReleaseMedia();Publish();break;
        }
        case Action::EndPreview:previewId.clear();ReleaseMedia();Publish();break;
        case Action::Remove: {
            if(networkBusy){error="WALLPAPER_BUSY";Publish();break;}
            const bool active=std::any_of(preferences.displays.begin(),preferences.displays.end(),[&](const auto& p){return p.wallpaperId==command.id;});
            if(active||previewId==command.id){error="WALLPAPER_MEDIA_IN_USE";Publish();break;}
            const auto result=library.Remove(command.id);if(!result.ok)error=result.error;
            else {catalogDirty=true;libraryDirty=true;}
            Publish();break;
        }
        default:Control(command);break;
        }
    }
    void Poll() {
        const auto now=GetTickCount64();
        const bool inactive=Inactive();
        const auto generation=resumeGeneration.load();
        const bool resumed=generation!=observedResumeGeneration;
        observedResumeGeneration=generation;
        auto current=EnumerateMpvDisplays();bool changed=current.size()!=displays.size();
        if(!changed)for(std::size_t i=0;i<current.size();++i)
            if(current[i].id!=displays[i].id||!EqualRect(&current[i].bounds,&displays[i].bounds)){changed=true;break;}
        displays=std::move(current);
        if(changed)++gpuRefreshGeneration;
        if(resumed||changed){
            desktopWaitUntil=now+DesktopWaitMs;
            for(const auto& pref:preferences.displays){ResetRecovery(pref.display,now);pendingGpuRefresh.insert(pref.display);}
        }
        for(const auto id:controller->ActiveDisplays()) {
            if(std::none_of(displays.begin(),displays.end(),[&](const auto& d){return d.id==id;})){
                controller->Stop(id);automaticPause.erase(id);changed=true;
            }
        }
        for(const auto& pref:preferences.displays) {
            const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
            if(display==displays.end())continue;
            const bool shouldPause=inactive||((balancedMode||preferences.pauseFullscreen)&&Covered(*display));
            auto& pausedSince=systemPausedSince[pref.display];
            if(shouldPause){if(!pausedSince)pausedSince=now;}else pausedSince=0;
            const auto entry=library.Find(pref.wallpaperId);
            const auto linked=workshop.projects.find(pref.wallpaperId);
            const bool video=entry?entry->item.kind==lume::wallpaper::MediaKind::Video:
                linked!=workshop.projects.end()&&linked->second.Video();
            if(shouldPause&&pausedSince&&now-pausedSince>=Interval(ParkAfterMs)&&video){
                // The Windows sign-in still remains in place. Reclaim the GPU,
                // decoder and process during long display-off/locked periods;
                // the saved preference is deliberately left untouched.
                if(parked.insert(pref.display).second){
                    controller->Stop(pref.display);healthySince.erase(pref.display);errors[pref.display].clear();changed=true;
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" player parked while desktop covered or inactive");
                }
                if(!pref.paused)automaticPause.insert(pref.display);else automaticPause.erase(pref.display);
                continue;
            }
            if(parked.count(pref.display)){
                if(shouldPause)continue;
                parked.erase(pref.display);ResetRecovery(pref.display,now);changed=true;
                RecoveryAttempt(pref.display,now);StartPlayback(pref);continue;
            }
            // A normal fullscreen/desktop transition only changes pause. Keep
            // the healthy player and its last frame attached; rebuilding here
            // exposes the static wallpaper on every return or taskbar switch.
            // Power/display notifications still request fresh GPU resources,
            // and EnsurePlayback below recovers a stalled or failed player.
            if(pendingGpuRefresh.count(pref.display)&&!shouldPause&&video&&controller->IsRunning(pref.display)){
                const auto previous=lastPlayerRebuildAt.find(pref.display);
                const auto builtGeneration=lastPlayerGpuGeneration.find(pref.display);
                if(previous!=lastPlayerRebuildAt.end()&&now-previous->second<ResumeCoalesceMs&&
                    builtGeneration!=lastPlayerGpuGeneration.end()&&builtGeneration->second==gpuRefreshGeneration.load()){
                    // Resume, unlock and display-on normally arrive together.
                    // A recent start from before a new return is not fresh:
                    // coalesce only a player built for this resource generation.
                    pendingGpuRefresh.erase(pref.display);
                }else{
                    RecoveryAttempt(pref.display,now);
                    controller->Stop(pref.display);
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" rebuilding GPU resources after desktop resume");
                    StartPlayback(pref);changed=true;continue;
                }
            }
            if(!controller->IsRunning(pref.display)) {
                if(errors[pref.display].empty()){
                    errors[pref.display]="WALLPAPER_PLAYER_EXITED";changed=true;
                    const auto code=controller->ExitCode(pref.display);
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" player exited, code "+
                        (code?diag::ExitCodeText(*code):std::string("unknown"))+", last private "+std::to_string(lastPrivate[pref.display]>>20)+" MB");
                }
                const bool desktop=errors[pref.display]=="MPV_DESKTOP_NOT_READY"&&GetTickCount64()<desktopWaitUntil;
                if(GetTickCount64()>=retryAfter[pref.display]) {
                    if(desktop)retryAfter[pref.display]=GetTickCount64()+DesktopRetryMs;
                    else RecoveryAttempt(pref.display,GetTickCount64());
                    StartPlayback(pref);changed=true;
                }
                continue;
            }
            if(!controller->EnsurePlayback(pref.display,pref.paused||shouldPause)) {
                errors[pref.display]=controller->LastError();changed=true;
                healthySince.erase(pref.display);
                if(GetTickCount64()>=retryAfter[pref.display]) {
                    RecoveryAttempt(pref.display,GetTickCount64());
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" playback recovery: "+errors[pref.display]);
                    controller->Stop(pref.display);StartPlayback(pref);
                }
                continue;
            }
            if(!errors[pref.display].empty()){errors[pref.display].clear();changed=true;}
            // Reconcile the actual player on every poll, even if a previous
            // pause write succeeded but its acknowledgement was lost. Intent
            // comes from the current manual/system policy, never an old edge.
            const bool wasAutomatic=automaticPause.count(pref.display)!=0;
            if(!pref.paused&&shouldPause)automaticPause.insert(pref.display);else automaticPause.erase(pref.display);
            changed=changed||(wasAutomatic!=(automaticPause.count(pref.display)!=0));
            auto& healthy=healthySince[pref.display];
            if(!healthy)healthy=now;
            if(retries[pref.display]&&now-healthy>=Interval(RecoveryHealthyMs)){
                retries[pref.display]=0;retryAfter[pref.display]=0;
            }
            // Some GPU drivers make mpv grow without bound over hours of looping
            // (users saw 15 GB overnight). Restart the player once it is clearly
            // past normal use: while hidden past the soft limit, at once past the
            // hard one. Start keeps media, pause, volume and fit.
            const auto bytes=options.verification&&options.verificationParent&&options.verificationPrivateBytes?
                options.verificationPrivateBytes(pref.display):controller->PrivateBytes(pref.display);
            if(bytes){
                lastPrivate[pref.display]=bytes;
                const bool hidden=inactive||pref.paused||automaticPause.count(pref.display);
                if(bytes>=(hidden?MpvSoftMemoryLimit:MpvHardMemoryLimit)){
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" player at "+std::to_string(bytes>>20)+
                        " MB private, restarting ("+(hidden?"hidden":"visible")+")");
                }
                if(bytes>=(hidden?MpvSoftMemoryLimit:MpvHardMemoryLimit)&&GetTickCount64()>=retryAfter[pref.display]){
                    RecoveryAttempt(pref.display,GetTickCount64());
                    // Recover preserves the player's pause state. Keep its automatic
                    // ownership too, so the next poll can resume it even when the
                    // covering app, lock or display-off condition ended mid-restart.
                    const auto refreshGeneration=gpuRefreshGeneration.load();
                    if(controller->Recover(pref.display)){
                        lastPlayerRebuildAt[pref.display]=GetTickCount64();
                        lastPlayerGpuGeneration[pref.display]=refreshGeneration;pendingGpuRefresh.erase(pref.display);
                    }else errors[pref.display]=controller->LastError();
                    changed=true;continue;
                }
            }
        }
        if(!options.verification&&scheduleEnabled&&!schedule.empty()){
            SYSTEMTIME local{};GetLocalTime(&local);
            const std::string minute=std::string(1,static_cast<char>('0'+local.wHour/10))+
                static_cast<char>('0'+local.wHour%10)+":"+static_cast<char>('0'+local.wMinute/10)+
                static_cast<char>('0'+local.wMinute%10);
            const ScheduleEntry* active=nullptr;
            for(const auto& entry:schedule)if(entry.time<=minute)active=&entry;
            if(!active)active=&schedule.back();
            const auto key=active->time+"|"+active->id;
            if(key!=lastScheduleKey){
                lastScheduleKey=key;
                ApplyScheduleEntry(*active);
                changed=true;
            }
        }
        if(!options.verification&&playlistEnabled&&!playlist.empty()&&
            (playlistIndex<0||(playlist.size()>1&&PlaylistRemaining(now)==0))){
            StepPlaylist();
            if(playlistSettings.mode=="daily")SavePlaylist();
            changed=true;
        }
        UpdateResourceMonitor();
        Heartbeat();
        ReleaseMedia();if(changed)Publish();
    }
    // Windows shows its own desktop wallpaper from sign-in until Lume starts.
    // Make that a still of the Lume wallpaper (a video's first frame), so the
    // desktop looks right at once and the live wallpaper simply takes over.
    // frames.json keeps which still each display has and the user's own
    // wallpaper, put back when the Lume wallpaper is removed.
    fs::path FramesDirectory()const{return fs::u8path(options.root)/"frames";}
    Json& Frames(){
        if(!framesLoaded){
            framesLoaded=true;
            std::ifstream in(FramesDirectory()/"frames.json",std::ios::binary);
            frames=in?Json::parse(in,nullptr,false):Json::object();
            if(!frames.is_object())frames=Json::object();
        }
        return frames;
    }
    void SaveFrames(){
        std::error_code fsError;fs::create_directories(FramesDirectory(),fsError);
        const auto file=FramesDirectory()/"frames.json",temp=FramesDirectory()/"frames.json.tmp";
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out<<Frames().dump(2);if(!out)return;}
        MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING);
    }
    void ApplySignInStill(const lume::wallpaper::PlaybackPreference& pref){
        if(options.verification)return;
        const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
        if(display==displays.end())return;
        const auto key=pref.wallpaperId+(pref.cover?"|cover":"|fit");
        auto& entry=Frames()[std::to_string(pref.display)];
        if(!entry.is_object())entry=Json::object();
        std::error_code fsError;
        const auto current=fs::u8path(entry.value("image",std::string{}));
        if(entry.value("key",std::string{})==key&&!current.empty()&&fs::is_regular_file(current,fsError))return;
        fs::create_directories(FramesDirectory(),fsError);
        // A new name per still: Windows keeps its cached copy for an unchanged path.
        const auto stamp=std::to_string(GetTickCount64());
        const auto image=FramesDirectory()/("display-"+std::to_string(pref.display)+"-"+stamp+".jpg");
        if(!controller->SaveFrame(pref.display,image.wstring())||!fs::is_regular_file(image,fsError)){
            diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still not captured: "+controller->LastError());
            return;
        }
        if(!entry.contains("original")){
            const auto original=net::SystemWallpaper(display->bounds);
            const auto path=original?Utf8(*original):std::string{};
            // Never remember one of Lume's own stills as the user's wallpaper.
            entry["original"]=path.find(FramesDirectory().u8string())==0?std::string{}:path;
        }
        if(!net::SetSystemWallpaper(display->bounds,image.wstring(),pref.cover)){
            fs::remove(image,fsError);
            diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still could not be set as the Windows wallpaper");
            return;
        }
        if(!current.empty()&&current!=image)fs::remove(current,fsError);
        entry["key"]=key;entry["image"]=image.u8string();
        SaveFrames();
        diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still set to "+pref.wallpaperId);
    }
    // Puts the user's own Windows wallpaper back (one display, or all of them).
    void RestoreSystemWallpaper(std::optional<std::uint64_t> only={}){
        if(options.verification)return;
        auto& all=Frames();
        bool changed=false;
        for(auto item=all.begin();item!=all.end();){
            const auto id=std::strtoull(item.key().c_str(),nullptr,10);
            if(only&&*only!=id){++item;continue;}
            const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==id;});
            const auto original=item.value().is_object()?item.value().value("original",std::string{}):std::string{};
            const auto image=item.value().is_object()?item.value().value("image",std::string{}):std::string{};
            std::error_code fsError;
            if(display!=displays.end()&&!original.empty()&&fs::is_regular_file(fs::u8path(original),fsError))
                net::SetSystemWallpaper(display->bounds,Wide(original),true);
            if(!image.empty())fs::remove(fs::u8path(image),fsError);
            item=all.erase(item);changed=true;
        }
        if(changed)SaveFrames();
    }
    void UpdateResourceMonitor() {
        if(!resourceMonitor||!controller)return;
        Json context=Json::array();
        for(const auto& pref:preferences.displays){
            const auto identity=controller->PlayerIdentity(pref.display);
            const auto pausedAt=systemPausedSince.find(pref.display);
            const bool systemPaused=Inactive()||(pausedAt!=systemPausedSince.end()&&pausedAt->second!=0);
            // A stable opaque grouping key, without local names or media URLs.
            std::uint64_t wallpaperKey=14695981039346656037ull;
            for(const unsigned char byte:pref.wallpaperId){wallpaperKey^=byte;wallpaperKey*=1099511628211ull;}
            const auto failure=errors.find(pref.display);
            const auto code=failure==errors.end()?std::string{}:failure->second;
            const bool running=controller->IsRunning(pref.display);
            context.push_back({{"displayId",std::to_string(pref.display)},
                {"wallpaperId",std::to_string(wallpaperKey)},
                {"pid",identity?identity->pid:DWORD{0}},
                {"createdFileTime",identity?std::to_string(identity->createdFileTime):"0"},
                {"state",!code.empty()?"failed":parked.count(pref.display)?"parked":running?
                    (pref.paused||systemPaused?"paused":"playing"):"stopped"},
                {"manualPaused",pref.paused},{"systemPaused",systemPaused},
                {"parked",parked.count(pref.display)!=0},{"error",code}});
        }
        resourceMonitor->Update(std::move(context));
    }
    // One line every ten minutes, alongside the separate bounded minute history.
    void Heartbeat() {
        const auto now=GetTickCount64();
        if(lastHeartbeat&&now-lastHeartbeat<HeartbeatMs)return;
        lastHeartbeat=now;
        std::string line;
        for(const auto& pref:preferences.displays){
            line+=" display "+std::to_string(pref.display)+"="+pref.wallpaperId+" "+
                (parked.count(pref.display)?std::string("parked"):controller->IsRunning(pref.display)?
                    std::to_string(controller->PrivateBytes(pref.display)>>20)+"MB "+controller->PlaybackDiagnostics(pref.display):std::string("stopped"))+
                (pref.paused||automaticPause.count(pref.display)?" paused":"");
        }
        if(!line.empty())diag::Log("wallpaper","heartbeat"+line+(locked?" locked":"")+
            (suspended?" suspended":"")+(displayOff?" display-off":""));
    }
    void RunActor() {
        const auto historyDirectory=!options.verification?diag::Directory():
            options.verificationParent?fs::u8path(options.verificationResourceHistoryDirectory):fs::path{};
        if(!historyDirectory.empty())try{resourceMonitor=std::make_unique<WallpaperResourceMonitor>(historyDirectory,
            options.verification?options.verificationResourceHistoryIntervalMilliseconds:60000);}catch(...){lume::platform::windows::diag::Log("wallpaper","caught: resource monitor start");}
        controller=std::make_unique<MpvProcessController>(options.executable,options.verificationParent);
        controller->SetCancellation(&stopping);
        if(controller->SetBalancedMode(options.balancedMode)) {
            std::lock_guard<std::mutex> lock(queueMutex);
            balancedMode=options.balancedMode;balancedConfirmed=true;
            ConfirmUnchangedBalancedRequests();
        }
        std::error_code ec;playerAvailable=!options.executable.empty()&&fs::is_regular_file(options.executable,ec);
        library.SetProtectedResolver([this](const auto& entry){return ResolveProtected(entry);});
        const auto loaded=library.Load();
        if(!loaded.ok){error=loaded.error;writable=false;loadStatus="failed";}
        const auto config=preferencesStore.Load(SettingsPath());
        preferences=config.value;writable=writable&&config.writable;
        LoadSchedule();
        LoadPlaylist();
        LoadSavedPlaylists();
        if(!options.verification) {
            MSG startupMessage{};
            PeekMessageW(&startupMessage,nullptr,0,0,PM_NOREMOVE);
        }
        RefreshSavedPlaylists();
        loadStatus=writable?(library.Recovered()?"recovered":config.status):"failed";
        // Playback first: the saved wallpaper needs only the local library. The
        // online catalog cache (megabytes of JSON) is for the manager page.
        displays=EnumerateMpvDisplays();desktopWaitUntil=GetTickCount64()+DesktopWaitMs;
        if(!playWallpaper){
            // The saved entries stay on disk so turning the switch back on restores
            // them, but this session must not keep claiming work: an idle session
            // that always has work would spin its poll loop for nothing.
            preferences.displays.clear();
            retryAfter.clear();
        }
        if((scheduleEnabled&&!schedule.empty())||(playlistEnabled&&!playlist.empty())||
            (playWallpaper&&std::any_of(preferences.displays.begin(),preferences.displays.end(),
            [](const auto& pref){return pref.wallpaperId.rfind("we-",0)==0;})))RefreshWorkshop();
        if(playWallpaper) for(const auto& pref:preferences.displays) {
            if(stopping)break;
            if(std::any_of(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;})) {
                StartPlayback(pref);
                retryAfter[pref.display]=GetTickCount64()+(errors[pref.display]=="MPV_DESKTOP_NOT_READY"?DesktopRetryMs:5000);
            }
        }
        Publish();
        initializing=false;
        if(!work&&!NotificationPending())Publish();
        while(!stopping) {
            const bool scheduleActive=scheduleEnabled&&!schedule.empty();
            const bool playlistActive=playlistEnabled&&!playlist.empty();
            DWORD wait=(scheduleActive||playlistActive)?5000:(preferences.displays.empty()?INFINITE:WaitingForDesktop()?static_cast<DWORD>(DesktopRetryMs):2000);
            if(!options.verification&&playlistActive&&playlist.size()>1&&playlistIndex>=0)
                wait=std::min(wait,static_cast<DWORD>(PlaylistRemaining(GetTickCount64())));
            MsgWaitForMultipleObjects(1,&wake,FALSE,wait,QS_ALLINPUT);
            MSG message{};
            while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if(message.message==WM_HOTKEY) {
                    const auto found=playlistHotkeys.find(static_cast<int>(message.wParam));
                    if(found!=playlistHotkeys.end())ActivatePlaylist(found->second);
                    continue;
                }
                TranslateMessage(&message);DispatchMessageW(&message);
            }
            std::deque<Job> pending;
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                // Terminal callbacks have reserved capacity, not priority:
                // earlier Stop/Cancel jobs must precede a completed download.
                while(!jobs.empty()||!completions.empty()) {
                    auto& source=jobs.empty()?completions:completions.empty()?jobs:
                        jobs.front().sequence<completions.front().sequence?jobs:completions;
                    pending.push_back(std::move(source.front()));source.pop_front();
                }
            }
            for(auto& job:pending){if(stopping)break;job.run();--pendingCommands;}
            if(rejected.exchange(false)&&!stopping){error="WALLPAPER_BUSY";Publish();}
            if(!stopping)Poll();
            // A page can close while a command is queued. Notify again after
            // the final command finishes so Shell can reevaluate keep-alive.
            if(!stopping&&!pending.empty()&&!pendingCommands&&!work&&!NotificationPending())Publish();
        }
        for(const auto& entry:playlistHotkeys)UnregisterHotKey(nullptr,entry.first);
        playlistHotkeys.clear();
        cancel=true;if(network.joinable())network.join();
        for(auto id:controller->ActiveDisplays())controller->Stop(id);
        UpdateResourceMonitor();resourceMonitor.reset();
        media.Stop();mediaUrls.clear();controller.reset();work=false;pendingCommands=0;initializing=false;
    }
    bool Restore() {
        if(stopping)return false;
        if(actor.joinable())return true;
        if(options.root.empty())return false;
        // Disabled means disabled: no player and no WorkerW takeover, so the
        // user's own wallpaper tool keeps the desktop layer it owns. The
        // actor still runs so the page can enumerate, download and preview.
        playWallpaper=options.dynamicWallpaper;
        std::error_code ec;fs::create_directories(fs::u8path(options.root)/"media",ec);if(ec)return false;
        wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!wake)return false;
        actorFinished=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!actorFinished){CloseHandle(wake);wake=nullptr;return false;}
        WNDCLASSEXW klass{};klass.cbSize=sizeof(klass);klass.hInstance=instance;klass.lpfnWndProc=WindowProc;
        klass.lpszClassName=L"LumeNativeWallpaperSession";
        if(!RegisterClassExW(&klass)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){
            CloseHandle(wake);wake=nullptr;CloseHandle(actorFinished);actorFinished=nullptr;return false;
        }
        window=CreateWindowExW(0,klass.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,instance,this);
        if(!window){
            CloseHandle(wake);wake=nullptr;CloseHandle(actorFinished);actorFinished=nullptr;return false;
        }
        if(!options.verification) {
            WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
            power=RegisterPowerSettingNotification(window,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
        }
        initializing=true;
        try{
            std::lock_guard<std::mutex> lock(queueMutex);
            acceptingBalanced=true;
            actor=std::thread([this] {
            try{RunActor();}catch(...){
                {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    CancelBalancedRequests();
                }
                cancel=true;if(network.joinable())network.join();
                error="WALLPAPER_RUNTIME_FAILED";work=false;pendingCommands=0;initializing=false;
                if(controller){for(auto id:controller->ActiveDisplays())controller->Stop(id);}
                resourceMonitor.reset();
                media.Stop();mediaUrls.clear();
                try{Publish();}catch(...){lume::platform::windows::diag::Log("wallpaper","caught: publish while stopping wallpaper runtime");}
                controller.reset();
            }
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                CancelBalancedRequests();
            }
            SetEvent(actorFinished);
        });}catch(...){Shutdown();return false;}
        return true;
    }
    void Shutdown() {
        *admissionAlive=false;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            stopping=true;cancel=true;CancelBalancedRequests();if(wake)SetEvent(wake);
        }
        if(actor.joinable()) {
            // Destroying an actor-owned child can synchronously notify its
            // UI-thread parent. A plain join would block both threads.
            // Only service sent messages; do not reenter page/timer callbacks
            // or consume WM_QUIT while ownership is being torn down.
            while(MsgWaitForMultipleObjectsEx(1,&actorFinished,INFINITE,QS_SENDMESSAGE,
                MWMO_INPUTAVAILABLE)!=WAIT_OBJECT_0) {
                MSG sent{};PeekMessageW(&sent,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
            }
            actor.join();
        }
        if(network.joinable())network.join();
        workshopCovers.Stop();media.Stop();work=false;pendingCommands=0;initializing=false;
        if(power){UnregisterPowerSettingNotification(power);power=nullptr;}
        if(window){WTSUnRegisterSessionNotification(window);DestroyWindow(window);window=nullptr;}
        if(wake){CloseHandle(wake);wake=nullptr;}
        if(actorFinished){CloseHandle(actorFinished);actorFinished=nullptr;}
        std::lock_guard<std::mutex> lock(queueMutex);jobs.clear();completions.clear();
    }
};
WallpaperSession::WallpaperSession(HINSTANCE instance,WallpaperSessionOptions options,Notify notify)
    :impl_(std::make_unique<Impl>(instance,std::move(options),std::move(notify))){}
WallpaperSession::~WallpaperSession(){Shutdown();}
bool WallpaperSession::Restore(){return impl_->Restore();}
bool WallpaperSession::SetBalancedMode(bool enabled){return impl_->SetBalancedMode(enabled);}
void WallpaperSession::SetManagerOpen(bool open) {
    {
        std::lock_guard<std::mutex> lock(impl_->snapshotMutex);
        impl_->managerOpen=open;
    }
    if(!open)impl_->Complete([self=impl_.get()]{if(self->catalogChecked)self->Publish();});
}
void WallpaperSession::HandlePage(const ui::WallpaperPageCommand& command,HWND owner) {
    if(impl_->stopping)return;
    if(command.action==Action::Cancel){++impl_->importCancellation;impl_->cancel=true;}
    std::string path;
    if(command.action==Action::Import){if(impl_->options.verification)return;path=ChooseMedia(owner);if(path.empty())return;}
    const auto requestCancellation=impl_->importCancellation.load();
    impl_->Enqueue([self=impl_.get(),command,path=std::move(path),requestCancellation]{
        self->Command(command,path,requestCancellation);
    });
}
void WallpaperSession::HandleDroppedFiles(std::vector<std::wstring> paths) {
    if(impl_->stopping||paths.empty())return;
    const auto requestCancellation=impl_->importCancellation.load();
    std::vector<std::string> imported;
    imported.reserve(paths.size());
    for(const auto& path:paths) {
        // Keep invalid inputs in order so the worker reports the first error.
        imported.push_back(path.size()>32767?std::string{}:Utf8(path));
    }
    impl_->Enqueue([self=impl_.get(),imported=std::move(imported),requestCancellation]{
        self->ImportFiles(std::move(imported),requestCancellation);
    });
}
std::wstring WallpaperSession::State()const{return impl_->Snapshot();}
bool WallpaperSession::IsOfficialId(std::string_view id)const {
    if(!ui::ValidWallpaperId(id)||impl_->stopping)return false;
    std::lock_guard<std::mutex> lock(impl_->snapshotMutex);
    const auto& items=impl_->publishedCatalog->items;
    if(std::any_of(items.begin(),items.end(),[&](const auto& item){return item.id==id;}))return true;
    const auto records=impl_->snapshot.find("library");
    if(records!=impl_->snapshot.end()&&records->is_array())
        for(const auto& item:*records)if(item.value("official",false)&&item.value("id",std::string{})==id)return true;
    return false;
}
std::wstring WallpaperSession::MediaDirectory()const {
    return impl_->options.root.empty()?std::wstring{}:(fs::u8path(impl_->options.root)/"media").wstring();
}
bool WallpaperSession::HasWork()const{return impl_->work||impl_->initializing||impl_->pendingCommands!=0;}
void WallpaperSession::Shutdown(){impl_->Shutdown();}
}
