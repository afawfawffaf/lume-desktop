#include "apps/shell/music_page_session.h"

#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "vendor/nlohmann/json.hpp"

#include <set>
#include <map>
#include <utility>

namespace lume::shell {
using platform::windows::MusicPageWindow;
using platform::windows::MusicPageWindowOptions;
namespace {

using Json = nlohmann::json;
const std::set<std::string> componentIds{"dock","clock","calendar","weather","todayTodo","almanac","performance","spectrum","organizer","dynamicIsland","music"};

// The settings page speaks its own strict family, the same shape the desktop
// widget uses, so one malformed message cannot reach the card.
struct CardMessage {
    bool setSize = false;
    int width = 0, height = 0;
    bool reset = false;
};

std::optional<CardMessage> ParseCard(const std::wstring& input) {
    if (input.empty() || input.size() > 1024 || input.find(L'\0') != std::wstring::npos) return {};
    // Cheap prefix test before the strict parse. The card's own frame is the only
    // one this function understands, and strict parsing rejects arrays outright --
    // so probing every unrelated message (MV state, components) threw on each one
    // and filled the log with parse failures that were not real errors.
    if (input.find(L"\"music-page\"") == std::wstring::npos) return {};
    try {
        struct Invalid {};
        std::set<std::string> keys;
        const auto json = Json::parse(input.begin(), input.end(),
            [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > 1 || event == Json::parse_event_t::array_start ||
                    (event == Json::parse_event_t::object_start && depth != 0)) throw Invalid{};
                if (event == Json::parse_event_t::key &&
                    (!keys.insert(value.get<std::string>()).second || keys.size() > 5)) throw Invalid{};
                return true;
            });
        if (!json.is_object() || !json.contains("version") || !json["version"].is_number_integer() ||
            json["version"] != 1 || !json.contains("scope") || json["scope"] != "music-page" ||
            !json.contains("action") || !json["action"].is_string())
            return {};
        const auto action = json["action"].get<std::string>();
        if (action == "snapshot" && json.size() == 3) return CardMessage{};
        if (action == "reset" && json.size() == 3) return CardMessage{false, 0, 0, true};
        if (action == "setSize" && json.size() == 5 && json.contains("width") && json.contains("height") &&
            json["width"].is_number_integer() && json["height"].is_number_integer()) {
            const auto width = json["width"].get<int>(), height = json["height"].get<int>();
            if (width <= 0 || height <= 0) return {};
            return CardMessage{true, width, height, false};
        }
    } catch (...) { platform::windows::diag::Log("music-page", "caught: music card settings message parse"); }
    return {};
}
} // namespace

struct MusicPageSession::Impl {
    Impl(HINSTANCE instance, MusicPageSessionOptions options, CommandHandler commandHandler,
         PreferencesHandler preferencesHandler, BackgroundHandler backgroundHandler,
         SettingsHandler settingsHandler, ReadyHandler readyHandler,
         BilibiliHandler bilibiliHandler, MusicMvHandler musicMvHandler)
        : instance(instance), options(std::move(options)), commandHandler(std::move(commandHandler)),
          preferencesHandler(std::move(preferencesHandler)), backgroundHandler(std::move(backgroundHandler)),
          settingsHandler(std::move(settingsHandler)), readyHandler(std::move(readyHandler)),
          bilibiliHandler(std::move(bilibiliHandler)), musicMvHandler(std::move(musicMvHandler)),
          store(this->options.files ? *this->options.files : localFiles, MusicPageWindow::Limits) {
        for(const auto& id:componentIds)components[id]=true;
        try {
            auto& files=this->options.files?*this->options.files:localFiles;std::string bytes;
            if(!this->options.path.empty()&&files.ReadBounded(this->options.path+".components.json",4096,bytes)) {
                const auto parsed=Json::parse(bytes);
                if(parsed.is_object()&&parsed.size()==2&&parsed.value("version",0)==1&&parsed.contains("components")) {
                    const auto& values=parsed["components"];
                    // 逐项读取，不要求条目数完全相等：新增组件（比如本 fork 的
                    // music）之后，旧配置文件里少一项，原来那种 size 相等判断会
                    // 把整份配置丢掉，用户此前的开关全部回退成默认值。
                    // 现在只认已知 id 的布尔值，缺失的项保持默认（true）。
                    if(values.is_object()){
                        for(const auto& id:componentIds)
                            if(values.contains(id)&&values[id].is_boolean())
                                components[id]=values[id].get<bool>();
                    }
                }
            }
        }catch(...){platform::windows::diag::Log("music-page","caught: music card components load");}
    }

    std::wstring ComponentState() const {
        const auto text=Json{{"version",1},{"type","music-components-state"},{"components",components},{"error",componentError}}.dump();
        return {text.begin(),text.end()};
    }
    std::optional<std::wstring> HandleComponents(const std::wstring& message) {
        if(message.size()>1024)return {};
        // Same reasoning as ParseCard: this parser rejects arrays, so probing a
        // message addressed to another scope logs a failure per frame.
        if(message.find(L"\"music-components\"")==std::wstring::npos)return {};
        try {
            std::set<std::string> keys;
            const auto value=Json::parse(message.begin(),message.end(),[&](int depth,Json::parse_event_t event,Json& item){
                if(depth>1||event==Json::parse_event_t::array_start)throw std::runtime_error("invalid depth");
                if(event==Json::parse_event_t::key&&!keys.insert(item.get<std::string>()).second)throw std::runtime_error("duplicate key");return true;});
            if(!value.is_object()||value.value("version",0)!=1||value.value("scope","")!="music-components")return {};
            const auto action=value.value("action","");
            if(action=="snapshot"&&value.size()==3)return ComponentState();
            if(stopped||action!="setVisible"||value.size()!=5||!value.contains("id")||!value["id"].is_string()||
               !componentIds.count(value["id"].get<std::string>())||!value.contains("value")||!value["value"].is_boolean())return {};
            auto next=components;next[value["id"].get<std::string>()]=value["value"].get<bool>();
            auto& files=options.files?*options.files:localFiles;
            const auto path=options.path+".components.json",temporary=path+".tmp";
            componentError.clear();
            if(options.path.empty()||!files.Write(temporary,Json{{"version",1},{"components",next}}.dump())||!files.Rename(temporary,path)){
                componentError="save";return ComponentState();
            }
            components=std::move(next);return ComponentState();
        }catch(...){platform::windows::diag::Log("music-page","caught: music card components message");return {};}
    }

    ~Impl() { Shutdown(); }

    void Persist(const widget::Preferences& bounds) {
        if (stopped || options.path.empty() || options.path.find('\0') != std::string::npos) return;
        if (!widget::Valid(bounds, MusicPageWindow::Limits)) return;
        try {
            if (store.Save(options.path, bounds)) saved = bounds;
        } catch (...) { platform::windows::diag::Log("music-page", "caught: music card bounds save"); }
    }

    bool Open(bool floating) {
        if (stopped) return false;
        if (window.IsOpen()) return true;
        // The saved rectangle is the starting point for a fresh window; the
        // window re-reads it itself, this copy is for State() before it opens.
        if (!options.path.empty() && options.path.find('\0') == std::string::npos) {
            try {
                const auto loaded = store.Load(options.path);
                if (loaded.state != widget::LoadState::Failed) saved = loaded.value;
            } catch (...) { platform::windows::diag::Log("music-page", "caught: music card bounds load"); }
        }
        return window.Open(
            instance,
            [this](const std::wstring& message) {
                if (stopped) return;
                // The settings page and the card share one preferences queue, so
                // the card's edits must reach the shell's music-preferences
                // session rather than the window's own private channel.
                if (const auto command = ui::ParseMusicPreferencesPageJson(message)) {
                    if (!preferencesHandler) return;
                    const auto callback = preferencesHandler;
                    try { callback(*command); } catch (...) { platform::windows::diag::Log("music-page", "caught: music preferences command callback"); }
                    return;
                }
                // Background media is shared with the main window, so the card's
                // choice goes through the same session that owns the file.
                if (const auto command = ui::ParseMusicBackgroundPageJson(message)) {
                    if (!backgroundHandler) return;
                    const auto callback = backgroundHandler;
                    try { callback(*command); } catch (...) { platform::windows::diag::Log("music-page", "caught: music background command callback"); }
                    return;
                }
                // B站登录：卡片是独立 WebView，命令无法经主窗口那条路进来。
                if (ui::BilibiliAccountCommand bilibili; ui::ParseBilibiliAccountCommand(message, bilibili)) {
                    if (!bilibiliHandler) return;
                    const auto callback = bilibiliHandler;
                    try { callback(bilibili); } catch (...) { platform::windows::diag::Log("music-page", "caught: bilibili account command callback"); }
                    return;
                }
                // MV 设置同理：没有这条路由，卡片上的开关/锁定/搜索/偏移全被丢掉。
                if (ui::MusicMvCommand mv; ui::ParseMusicMvCommand(message, mv)) {
                    if (!musicMvHandler) return;
                    const auto callback = musicMvHandler;
                    try { callback(mv); } catch (...) { platform::windows::diag::Log("music-page", "caught: music mv command callback"); }
                    return;
                }
                if (!commandHandler) return;
                // The card's own window gestures reach the shell here: "settings"
                // opens the manager's music page, which is where the same
                // controls live for anyone who prefers the full panel.
                if (message.find(L"music-page-window") != std::wstring::npos &&
                    message.find(L"\"settings\"") != std::wstring::npos) {
                    if (settingsHandler) {
                        const auto callback = settingsHandler;
                        try { callback(); } catch (...) { platform::windows::diag::Log("music-page", "caught: music settings callback"); }
                    }
                    return;
                }
                const auto command = ui::ParseMusicPageJson(message);
                if (!command) return;
                const auto callback = commandHandler;
                try { callback(*command); } catch (...) { platform::windows::diag::Log("music-page", "caught: music command callback"); }
            },
            [this] {
                // The page asks for its first frame as soon as its script runs,
                // so the card paints immediately instead of waiting for a tick.
                if (stopped || !readyHandler) return;
                const auto callback = readyHandler;
                try { callback(); } catch (...) { platform::windows::diag::Log("music-page", "caught: music page ready callback"); }
            },
            {},
            [this](const widget::Preferences& bounds) { Persist(bounds); }, L"",
            MusicPageWindowOptions{options.path, options.verification,
                                   options.files ? options.files : &localFiles, floating});
    }

    void Close() { window.Close(); }
    bool IsOpen() const { return window.IsOpen(); }
    void SetFloating(bool floating) { window.SetFloating(floating); }
    bool Floating() const { return window.Floating(); }

    void Shutdown() {
        if (stopped) return;
        stopped = true;
        commandHandler = {};
        preferencesHandler = {};
        backgroundHandler = {};
        settingsHandler = {};
        readyHandler = {};
        bilibiliHandler = {};
        musicMvHandler = {};
        window.Close();
    }

    widget::Preferences Current() const {
        if (window.IsOpen()) {
            const auto live = window.Bounds();
            if (widget::Valid(live, MusicPageWindow::Limits)) return live;
        }
        return saved;
    }

    std::wstring State() const {
        const auto bounds = Current();
        const auto text = Json{
            {"version", 1}, {"type", "music-page-state"},
            {"open", window.IsOpen()}, {"stopped", stopped},
            {"width", bounds.width}, {"height", bounds.height},
            {"minWidth", MusicPageWindow::Limits.minWidth},
            {"minHeight", MusicPageWindow::Limits.minHeight},
            {"maxWidth", MusicPageWindow::Limits.maxWidth},
            {"maxHeight", MusicPageWindow::Limits.maxHeight},
        }.dump();
        // Only fixed ASCII fields and integers cross the boundary.
        return std::wstring(text.begin(), text.end());
    }

    HINSTANCE instance;
    MusicPageSessionOptions options;
    CommandHandler commandHandler;
    PreferencesHandler preferencesHandler;
    BackgroundHandler backgroundHandler;
    SettingsHandler settingsHandler;
    ReadyHandler readyHandler;
    BilibiliHandler bilibiliHandler;
    MusicMvHandler musicMvHandler;
    platform::windows::LocalSettingsFileStore localFiles;
    widget::PreferencesStore store;
    MusicPageWindow window;
    widget::Preferences saved = widget::Defaults(MusicPageWindow::Limits);
    bool stopped = false;
    std::map<std::string,bool> components;
    std::string componentError;
};

MusicPageSession::MusicPageSession(HINSTANCE instance, MusicPageSessionOptions options,
                                   CommandHandler commandHandler, PreferencesHandler preferencesHandler,
                                   BackgroundHandler backgroundHandler, SettingsHandler settingsHandler,
                                   ReadyHandler readyHandler, BilibiliHandler bilibiliHandler,
                                   MusicMvHandler musicMvHandler)
    : impl_(std::make_unique<Impl>(instance, std::move(options), std::move(commandHandler),
                                   std::move(preferencesHandler), std::move(backgroundHandler),
                                   std::move(settingsHandler), std::move(readyHandler),
                                   std::move(bilibiliHandler), std::move(musicMvHandler))) {}
MusicPageSession::~MusicPageSession() = default;
bool MusicPageSession::Open(bool floating) { return impl_->Open(floating); }
void MusicPageSession::SetFloating(bool floating) { impl_->SetFloating(floating); }
bool MusicPageSession::Floating() const { return impl_->Floating(); }
void MusicPageSession::Close() { impl_->Close(); }
bool MusicPageSession::IsOpen() const { return impl_->IsOpen(); }
bool MusicPageSession::Ready() const { return impl_->window.Ready(); }
HWND MusicPageSession::Handle() const { return impl_->window.Handle(); }
void MusicPageSession::Post(const std::wstring& json) { impl_->window.Post(json); }

void MusicPageSession::ConfigureMusicFonts(std::wstring directory, MusicPageWindow::MusicFontAssetLookup lookup) {
    impl_->window.ConfigureMusicFonts(std::move(directory), std::move(lookup));
}

std::wstring MusicPageSession::State() const { return impl_->State(); }
std::wstring MusicPageSession::ComponentState() const { return impl_->ComponentState(); }
std::optional<std::wstring> MusicPageSession::HandleComponentMessage(const std::wstring& message) { return impl_->HandleComponents(message); }
bool MusicPageSession::ComponentVisible(const std::string& id) const {
    const auto item=impl_->components.find(id);return item==impl_->components.end()||item->second;
}
bool MusicPageSession::DesktopFullscreen() const { return impl_->window.DesktopFullscreen(); }

std::optional<std::wstring> MusicPageSession::HandleMessage(const std::wstring& message) {
    const auto parsed = ParseCard(message);
    if (!parsed) return {};
    if (impl_->stopped) return impl_->State();
    if (parsed->reset) {
        impl_->Persist(widget::Defaults(MusicPageWindow::Limits));
        return impl_->State();
    }
    if (parsed->setSize) {
        impl_->Persist(widget::Clamped(widget::Preferences{false, false, true, false, false, 0x2c2c2e,
                                                          impl_->saved.x, impl_->saved.y,
                                                          parsed->width, parsed->height},
                                       MusicPageWindow::Limits));
        return impl_->State();
    }
    return impl_->State();
}

void MusicPageSession::Shutdown() { impl_->Shutdown(); }

} // namespace lume::shell
