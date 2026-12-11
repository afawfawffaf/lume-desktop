#include "apps/shell/music_desktop_session.h"

#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "vendor/nlohmann/json.hpp"

#include <set>
#include <utility>

namespace lume::shell {
namespace {

using Json = nlohmann::json;
using platform::windows::MusicDesktopControls;
using platform::windows::WidgetAction;

struct Message {
    bool setEnabled = false;
    bool value = false;
};

std::optional<Message> Parse(const std::wstring& input) {
    // The desktop session sits mid-chain after every other handler has
    // declined. Messages from other scopes (the music page alone floods it
    // with visibility/loadLyrics) must decline QUIETLY, or the log fills with
    // thousands of parse failures per minute. Only JSON that actually names
    // this scope is worth parsing strictly.
    if (input.empty() || input.size() > 1024 || input.find(L'\0') != std::wstring::npos ||
        input.find(L"music-desktop") == std::wstring::npos) return {};
    try {
        struct Invalid {};
        std::set<std::string> keys;
        const auto json = Json::parse(input.begin(), input.end(),
            [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > 1 || event == Json::parse_event_t::array_start ||
                    (event == Json::parse_event_t::object_start && depth != 0)) throw Invalid{};
                if (event == Json::parse_event_t::key &&
                    (!keys.insert(value.get<std::string>()).second || keys.size() > 4)) throw Invalid{};
                return true;
            });
        if (!json.is_object() || !json.contains("version") ||
            !json["version"].is_number_integer() || json["version"] != 1 ||
            !json.contains("scope") || json["scope"] != "music-desktop" ||
            !json.contains("action")) return {};
        if (json["action"] == "snapshot" && json.size() == 3) return Message{};
        if (json["action"] == "setEnabled" && json.size() == 4 &&
            json.contains("value") && json["value"].is_boolean())
            return Message{true, json["value"].get<bool>()};
        std::string narrow;
        for (const auto ch : input) narrow.push_back(ch > 0 && ch < 128 ? static_cast<char>(ch) : '?');
        platform::windows::diag::Log("music-desktop", "parsed but rejected action: " + json["action"].get<std::string>() + " input: " + narrow);
    } catch (...) {
        std::string narrow;
        narrow.reserve(std::min<size_t>(input.size(), 120));
        for (std::size_t i = 0; i < input.size() && i < 120; ++i)
            narrow.push_back(input[i] > 0 && input[i] < 128 ? static_cast<char>(input[i]) : '?');
        platform::windows::diag::Log("music-desktop", "caught: music desktop message parse: " + narrow);
    }
    return {};
}

struct Applying {
    bool& flag;
    explicit Applying(bool& value) : flag(value) { flag = true; }
    ~Applying() { flag = false; }
};

const char* LoadStatus(widget::LoadState state) {
    switch (state) {
    case widget::LoadState::Fresh: return "fresh";
    case widget::LoadState::Loaded: return "loaded";
    case widget::LoadState::Recovered: return "recovered";
    case widget::LoadState::Failed: return "failed";
    }
    return "failed";
}

} // namespace

struct MusicDesktopSession::Impl {
    Impl(HINSTANCE instance, MusicDesktopSessionOptions options, CommandHandler commandHandler,
         std::function<void()> openSettings, std::function<void()> expand)
        : options(std::move(options)), commandHandler(std::move(commandHandler)),
          openSettings(std::move(openSettings)),
          expand(std::move(expand)),
          store(this->options.files ? *this->options.files : localFiles, MusicDesktopControls::Limits),
          controls(instance, [this](const auto& command) {
              if (stopped || this->options.verification || !this->commandHandler) return;
              const auto callback = this->commandHandler;
              callback(command);
          }, [this](WidgetAction action, const auto& value) {
              Native(action, value);
              NotifyChanged();
          }, this->options.wake, [this] {
              // 鏈?fork 鏂板锛氬弻鍑诲皝闈㈡妸鍗＄墖鎵撳紑/鏀惰捣銆傞獙璇佹ā寮忎笉鏄剧ず浠讳綍鐣岄潰锛?
              // 鍙笂鎶ユ墜鍔挎湰韬€?
              if (stopped || this->options.verification || !this->expand) return;
              const auto callback = this->expand;
              try { callback(); } catch (...) { platform::windows::diag::Log("music-desktop", "caught: music card expand callback"); }
          }) {
        notifiedState = State();
    }

    ~Impl() {
        options.notify = {};
        Shutdown();
    }

    void NotifyChanged() {
        if (applying) return;
        const auto current = State();
        if (notifiedState == current) return;
        notifiedState = current;
        if (!options.notify) return;
        const auto callback = options.notify;
        try { callback(current); } catch (...) { platform::windows::diag::Log("music-desktop", "caught: music desktop notify callback"); }
    }

    bool Runtime(const widget::Preferences& value) noexcept {
        try {
            if (options.verification || !value.enabled) {
                controls.Hide();
                auto hidden = value;
                hidden.enabled = false;
                return controls.Configure(hidden);
            }
            if (!controls.Configure(value)) return false;
            if (controls.Visible() || controls.Show()) return true;
            controls.Hide();
        } catch (...) { platform::windows::diag::Log("music-desktop", "caught: music desktop runtime configure"); }
        return false;
    }

    bool Restore() {
        if (stopped || applying) return false;
        if (restored) return restoreOk;
        Applying guard(applying);
        restored = true;
        error.clear();
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            load = widget::LoadState::Failed;
            error = "path";
            return false;
        }
        try {
            const auto loaded = store.Load(options.path);
            prefs = loaded.value;
            load = loaded.state;
        } catch (...) {
            platform::windows::diag::Log("music-desktop", "caught: music desktop prefs load");
            load = widget::LoadState::Failed;
        }
        if (load == widget::LoadState::Failed) error = "load";
        bool mediaOk = true;
        if (!options.verification) {
            mediaOk = SUCCEEDED(controls.EnableSystemMediaControls());
            if (!mediaOk && error.empty()) error = "smtc";
        }
        const bool runtimeOk = Runtime(prefs);
        if (!runtimeOk) {
            controls.Hide();
            error = "runtime";
        }
        restoreOk = load != widget::LoadState::Failed && mediaOk && runtimeOk;
        return restoreOk;
    }

    bool Apply(widget::Preferences next) {
        if (stopped || applying || !restored) return false;
        Applying guard(applying);
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            error = "path";
            return false;
        }
        const auto previous = prefs;
        if (!widget::Valid(next, MusicDesktopControls::Limits) || !Runtime(next)) {
            error = Runtime(previous) ? "runtime" : "rollback";
            return false;
        }
        if (!options.verification && next.enabled) next = controls.Bounds();
        bool saved = false;
        try {
            saved = options.path.find('\0') == std::string::npos && store.Save(options.path, next);
        } catch (...) { platform::windows::diag::Log("music-desktop", "caught: music desktop prefs save"); }
        if (!saved) {
            error = Runtime(previous) ? "save" : "rollback";
            return false;
        }
        prefs = next;
        load = widget::LoadState::Loaded;
        error.clear();
        return true;
    }

    void Native(WidgetAction action, const widget::Preferences& value) {
        if (stopped || applying || !restored) return;
        switch (action) {
        case WidgetAction::Settings:
            if (openSettings) {
                const auto callback = openSettings;
                try { callback(); } catch (...) { error = "settings"; }
            }
            return;
        case WidgetAction::Close:
        case WidgetAction::Bounds:
        case WidgetAction::Reset:
        case WidgetAction::Lock:
        case WidgetAction::Liquid:
        case WidgetAction::Frosted:
            // The controls already applied the native action. prefs stays the
            // last committed value until persistence succeeds, for rollback.
            Apply(value);
            return;
        case WidgetAction::Refresh: return;
        }
    }

    void SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) {
        materialSelection = std::move(handler);
        if (!materialSelection) { controls.SetMaterialSelectionHandler({}); return; }
        controls.SetMaterialSelectionHandler([this](bool frosted, HWND source) {
            if (stopped || applying || !restored) return;
            const auto request = materialSelection;
            if (request) request({NativeMaterialTarget::MusicDesktop, frosted, {}, source});
        });
    }

    std::optional<std::wstring> HandleMaterialSelection(const NativeMaterialRequest& request) {
        if (stopped || applying || !restored || request.target != NativeMaterialTarget::MusicDesktop ||
            !request.id.empty() || !request.source || !IsWindow(request.source) ||
            controls.Handle() != request.source || !controls.Visible()) return {};
        auto next = prefs;
        next.frosted = request.frosted;
        const bool saved = Apply(next);
        return State(true, saved);
    }

    std::wstring State(bool applied = false, bool saved = false) const {
        const bool registered = !stopped && controls.SystemMediaControlsEnabled();
        const bool mediaFailed = !stopped && !options.verification && restored &&
                                 FAILED(controls.SystemMediaResult());
        const char* mediaStatus = stopped ? "stopped" : !restored ? "not-restored" :
            options.verification ? "verification" : mediaFailed ? "failed" :
            registered ? "ready" : "inactive";
        const auto text = Json{
            {"version", 1}, {"type", "music-desktop-state"},
            {"enabled", prefs.enabled}, {"running", Running()}, {"stopped", stopped},
            {"locked", prefs.locked}, {"material", prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"width", prefs.width}, {"height", prefs.height},
            {"loadStatus", restored ? LoadStatus(load) : "not-restored"},
            {"error", error.empty() && mediaFailed ? "smtc" : error},
            {"smtc", {{"registered", registered}, {"status", mediaStatus}}},
            {"result", applied ? "applied" : "snapshot"}, {"saved", saved}
        }.dump();
        // Only fixed ASCII fields/enums and numbers are exposed, never paths,
        // source URIs, metadata, HRESULTs or exception messages.
        return {text.begin(), text.end()};
    }

    std::optional<std::wstring> HandleMessage(const std::wstring& input) {
        const auto message = Parse(input);
        if (!message) return {};
        if (!message->setEnabled) return State();
        if (stopped || applying) return {};
        if (!restored) {
            error = "not-restored";
            return State(true, false);
        }
        auto next = prefs;
        next.enabled = message->value;
        const bool saved = Apply(next);
        return State(true, saved);
    }

    bool Running() const { return !stopped && controls.Visible(); }
    void Shutdown() {
        if (stopped) return;
        stopped = true;
        controls.Shutdown();
    }

    MusicDesktopSessionOptions options;
    CommandHandler commandHandler;
    // 鏈?fork 鏂板锛氬弻鍑诲皝闈㈡墦寮€妗岄潰姝岃瘝鍗＄墖銆?
    std::function<void()> expand;
    std::function<void()> openSettings;
    NativeMaterialSelectionHandler materialSelection;
    platform::windows::LocalSettingsFileStore localFiles;
    widget::PreferencesStore store;
    widget::Preferences prefs = widget::Defaults(MusicDesktopControls::Limits);
    widget::LoadState load = widget::LoadState::Fresh;
    bool stopped = false, applying = false, restored = false, restoreOk = false;
    std::string error;
    std::wstring notifiedState;
    MusicDesktopControls controls;
};

MusicDesktopSession::MusicDesktopSession(HINSTANCE instance, MusicDesktopSessionOptions options,
    CommandHandler commandHandler, std::function<void()> openSettings, std::function<void()> expand)
    : impl_(std::make_unique<Impl>(instance, std::move(options),
        std::move(commandHandler), std::move(openSettings), std::move(expand))) {}
MusicDesktopSession::~MusicDesktopSession() = default;
void MusicDesktopSession::SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) { impl_->SetMaterialSelectionHandler(std::move(handler)); }
std::optional<std::wstring> MusicDesktopSession::HandleMaterialSelection(const NativeMaterialRequest& request) {
    auto result = impl_->HandleMaterialSelection(request);
    if (result) impl_->NotifyChanged();
    return result;
}
bool MusicDesktopSession::Restore() {
    const bool ok = impl_->Restore();
    impl_->NotifyChanged();
    return ok;
}
void MusicDesktopSession::Update(const music::MusicSnapshot& snapshot) {
    if (!impl_->stopped) {
        impl_->controls.Update(snapshot);
        impl_->NotifyChanged();
    }
}
std::optional<std::wstring> MusicDesktopSession::HandleMessage(const std::wstring& message) {
    auto result = impl_->HandleMessage(message);
    if (result) impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::State() const { return impl_->State(); }
bool MusicDesktopSession::Running() const { return impl_->Running(); }
HWND MusicDesktopSession::Handle() const { return impl_->controls.Handle(); }
void MusicDesktopSession::Shutdown() {
    impl_->Shutdown();
    impl_->NotifyChanged();
}

} // namespace lume::shell
