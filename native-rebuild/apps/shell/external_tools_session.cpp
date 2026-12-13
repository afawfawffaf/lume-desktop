#include "apps/shell/external_tools_session.h"
#include "platform/windows/external_tools/external_tool_process.h"
#include "platform/windows/external_tools/external_tool_shortcut.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "vendor/nlohmann/json.hpp"
#include <atomic>
#include <array>
#include <filesystem>
#include <thread>

namespace lume::shell {
namespace {
constexpr UINT FinishedMessage = WM_APP + 143;

// The protocol is ASCII-only JSON, so paths must be converted rather than
// widened back; a non-ASCII user name would otherwise produce invalid UTF-8.
std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}

// Maps a page command to the mode it asks for. Keeping the table here means the
// page bridge stays a flat enum and the mapping is visible in one place.
std::optional<external_tools::Mode> ModeFor(ui::PageCommand command) {
    using external_tools::Mode;
    switch (command) {
        case ui::PageCommand::ExternalToolCapture: return Mode::Capture;
        case ui::PageCommand::ExternalToolPin: return Mode::Pin;
        case ui::PageCommand::ExternalToolLong: return Mode::Long;
        case ui::PageCommand::ExternalToolVideo: return Mode::Video;
        case ui::PageCommand::ExternalToolOcr: return Mode::Ocr;
        case ui::PageCommand::ExternalToolDemo: return Mode::Demo;
        case ui::PageCommand::ExternalToolEdit: return Mode::Edit;
        case ui::PageCommand::ExternalToolQr: return Mode::Qr;
        default: return std::nullopt;
    }
}
}  // namespace

struct ExternalToolsSession::Impl {
    Impl(HINSTANCE instance, Notify notify, std::wstring executable, Launcher launcher)
        : notify(std::move(notify)), executable(std::move(executable)), launcher(std::move(launcher)) {
        WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.hInstance = instance;
        wc.lpfnWndProc = WindowProc; wc.lpszClassName = L"LumeExternalToolsSession";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            error = "runtime";
            return;
        }
        window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0,
                                 HWND_MESSAGE, nullptr, instance, this);
        if (!window) error = "runtime";
    }
    ~Impl() { notify = {}; Shutdown(); }

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == FinishedMessage) {
            self->posted = false;
            // The launch itself ran on a worker thread; publishing the final
            // state here keeps every notify on the UI thread.
            if (self->notify && !self->stopped) self->notify(self->State(), false);
            return 0;
        }
        // RegisterHotKey delivers WM_HOTKEY to the registering window, so the
        // session owns the shortcuts end to end: no extra window is needed.
        // wParam is the hotkey id, which is HotkeyIdBase + slot.
        if (self && message == WM_HOTKEY && w >= 0x7e1 &&
            w < 0x7e1 + platform::windows::ExternalToolShortcut::SlotCount) {
            if (!self->stopped) {
                const auto mode = platform::windows::ExternalToolShortcut::SlotMode(w - 0x7e1);
                if (mode != external_tools::Mode::None) self->Handle(mode);
            }
            return 0;
        }        return DefWindowProcW(hwnd, message, w, l);
    }

    bool Available() const { return !executable.empty(); }

    // The worker only runs the child; the result is handed back to the UI
    // thread through the session window so State() is never read concurrently.
    void LaunchAsync(external_tools::Mode mode) {
        if (running.exchange(true)) return;
        lastError.clear();
        lastExitCode = 0;
        lastMode = mode;
        external_tools::Request request;
        request.mode = mode;
        request.executable = executable;
        if (Available())
            request.workingDirectory = std::filesystem::path(executable).parent_path().wstring();
        const HWND receiver = window;
        try {
            std::thread([this, request, receiver] {
                external_tools::Result result;
                if (!Available()) {
                    result.error = external_tools::Error::NotConfigured;
                } else if (launcher) {
                    result.error = external_tools::Error::None;
                    result = launcher(request);
                } else {
                    result = process.Run(request);
                }
                lastExitCode = result.exitCode;
                lastCompleted = result.completed;
                lastError = external_tools::ErrorName(result.error);
                running = false;
                if (receiver && !posted.exchange(true))
                    if (!PostMessageW(receiver, FinishedMessage, 0, 0)) posted = false;
            }).detach();
        } catch (...) {
            running = false;
            lastError = "launch";
        }
    }

    std::wstring State() const {
        const auto mode = external_tools::ModeName(lastMode);
        const auto value = nlohmann::json{
            {"version", 1}, {"type", "external-tools-state"},
            // A missing tool is an ordinary state, not a failure: the page shows
            // how to install it instead of reporting a broken feature.
            {"available", Available()},
            {"installed", Available()},
            {"running", running.load()},
            {"mode", mode ? mode : ""},
            {"error", Available() ? lastError : std::string("not-installed")},
            {"openError", openError},
            {"exitCode", lastExitCode},
            {"completed", lastCompleted},
            // The tool owns these folders; Lume only reports them so the page can
            // show where output lands and offer to open it.
            {"capturesDirectory", Utf8(locations.captures)},
            {"recordingsDirectory", Utf8(locations.recordings)},
            // Global shortcuts: one per mode. Lume owns the registrations so the
            // tool can stay closed, and the tool's own hotkeys are never touched.
            {"shortcuts", ShortcutsJson()},
            {"shortcutError", shortcutError},
            // Reported so the page can explain a terminated child instead of
            // silently showing nothing happened.
            {"result", running.load() ? "running" : "idle"}
        }.dump();
        return std::wstring(value.begin(), value.end()); // Protocol contains ASCII only.
    }

    std::optional<std::wstring> Handle(external_tools::Mode mode) {
        if (stopped) return std::nullopt;
        if (!Available()) {
            // Do not start a child that cannot exist; surface the state so the
            // page can point at the install instructions.
            lastError = "not-installed";
            lastMode = mode;
            return State();
        }
        if (running) {
            lastError = "busy";
            return State();
        }
        LaunchAsync(mode);
        return State();
    }

    // Opens one of the tool's own output folders. Lume does not choose the
    // location, so there is nothing to save; the request only reveals it.
    std::optional<std::wstring> OpenOutput(bool recordings) {
        if (stopped) return std::nullopt;
        const auto& directory = recordings ? locations.recordings : locations.captures;
        // A failure here is worth reporting, but it is not a launch failure;
        // keep the last launch error untouched so the two do not mask each other.
        if (!platform::windows::OpenExternalToolDirectory(directory)) openError = "open-directory";
        else openError.clear();
        return State();
    }

    // One entry per launchable mode: {"capture":1234,...}. A mode with no
    // shortcut is simply absent, so the page renders "click to set".
    nlohmann::json ShortcutsJson() const {
        auto value = nlohmann::json::object();
        for (std::size_t slot = 0; slot < platform::windows::ExternalToolShortcut::SlotCount; ++slot) {
            const auto code = shortcut.Shortcut(slot);
            if (!code) continue;
            const auto mode = platform::windows::ExternalToolShortcut::SlotMode(slot);
            if (const char* name = ModeName(mode); name && *name) value[name] = code;
        }
        return value;
    }

    // Shortcut preferences live beside the other Lume settings. Reading is best
    // effort: a missing file just means "no shortcut yet".
    void LoadPreferences() {
        const auto root = platform::windows::GetUserDataRootPath();
        if (root.empty()) return;
        preferencesPath = (std::filesystem::path(root) / L"external-tools.json").u8string();
        std::string text;
        const platform::windows::LocalSettingsFileStore store;
        if (!store.ReadBounded(preferencesPath, 16384, text)) return;
        const auto value = nlohmann::json::parse(text, nullptr, false);
        if (!value.is_object()) return;
        // "shortcuts" is the current shape; "shortcutCode" is the earlier single
        // shortcut, still read so an existing setting is not lost on upgrade.
        if (const auto table = value.find("shortcuts"); table != value.end() && table->is_object()) {
            for (auto item = table->begin(); item != table->end(); ++item) {
                // 同 HandleMessage：普通正整数是 signed，不能只认 unsigned。
                if (!item->is_number_integer()) continue;
                const auto raw = item->get<std::int64_t>();
                if (raw <= 0 || raw > 0xffff) continue;
                const auto mode = external_tools::ParseMode(item.key());
                if (!mode) continue;
                const auto slot = platform::windows::ExternalToolShortcut::ModeSlot(*mode);
                if (slot < platform::windows::ExternalToolShortcut::SlotCount)
                    savedShortcuts[slot] = static_cast<unsigned>(raw);
            }
        } else if (const auto legacy = value.find("shortcutCode"); legacy != value.end() && legacy->is_number_integer()) {
            const auto raw = legacy->get<std::int64_t>();
            if (raw > 0 && raw <= 0xffff) {
                const auto slot = platform::windows::ExternalToolShortcut::ModeSlot(external_tools::Mode::Capture);
                savedShortcuts[slot] = static_cast<unsigned>(raw);
            }
        }
    }

    bool SavePreferences() const {
        if (preferencesPath.empty()) return false;
        // 只更新 shortcuts，其余字段（尤其是用户配的 snowAir 路径）必须原样保留，
        // 否则保存快捷键会把安装路径整个覆盖掉。
        nlohmann::json value = nlohmann::json::object();
        platform::windows::LocalSettingsFileStore store;
        std::string existing;
        if (store.ReadBounded(preferencesPath, 16384, existing)) {
            auto parsed = nlohmann::json::parse(existing, nullptr, false);
            if (parsed.is_object()) value = std::move(parsed);
        }
        value["shortcuts"] = ShortcutsJson();
        return store.Write(preferencesPath, value.dump(2));
    }

    // Applies a new combination for one mode. A taken combination is reported
    // rather than silently ignored, and the previous one stays registered.
    std::optional<std::wstring> SetShortcut(external_tools::Mode mode, unsigned code) {
        if (stopped) return std::nullopt;
        const auto slot = platform::windows::ExternalToolShortcut::ModeSlot(mode);
        if (slot >= platform::windows::ExternalToolShortcut::SlotCount) return std::nullopt;
        if (!shortcut.Configure(slot, code)) {
            // Another program owns that combination. Keep the message so the
            // page can say so instead of leaving the row looking unset. A plain
            // key with no modifier also lands here, which is intended: it would
            // swallow that key system-wide.
            platform::windows::diag::Log("external-tool", "shortcut unavailable, mode=" +
                std::string(ModeName(mode) ? ModeName(mode) : "?") + " code=" + std::to_string(code));
            shortcutError = "shortcut-unavailable";
            return State();
        }
        shortcutError.clear();
        SavePreferences();
        return State();
    }

    bool Shutdown() {
        if (stopped) return true;
        stopped = true;
        // Flip the cancellation the worker already observes, then ask for a
        // stop: the job object guarantees the child does not survive us either
        // way, but this ends it promptly rather than after the deadline.
        cancel = true;
        process.RequestStop();
        return true;
    }

    Notify notify;
    std::wstring executable;
    Launcher launcher;
    // Resolved once at Restore; the tool's own convention, never changed here.
    external_tools::OutputLocations locations;
    // Shutdown flips this; the worker's ExternalToolProcess observes it and
    // terminates the child instead of waiting out the deadline.
    std::atomic_bool cancel{false};
    platform::windows::ExternalToolProcess process{cancel};
    HWND window = nullptr;
    std::atomic_bool posted{false};
    std::atomic_bool running{false};
    bool stopped = false;
    std::string error;
    std::string lastError;
    // Kept separate: a directory that will not open must not look like a failed
    // capture, and vice versa.
    std::string openError;
    std::string shortcutError;
    external_tools::Mode lastMode = external_tools::Mode::None;
    std::uint32_t lastExitCode = 0;
    bool lastCompleted = false;
    // Shortcut state: one registered combination per mode slot.
    platform::windows::ExternalToolShortcut shortcut;
    std::array<unsigned, platform::windows::ExternalToolShortcut::SlotCount> savedShortcuts{};
    std::string preferencesPath;
};

ExternalToolsSession::ExternalToolsSession(HINSTANCE instance, Notify notify, std::wstring executable,
                                           Launcher launcher)
    : impl_(std::make_unique<Impl>(instance, std::move(notify), std::move(executable), std::move(launcher))) {}
ExternalToolsSession::~ExternalToolsSession() = default;

bool ExternalToolsSession::Restore() {
    if (impl_->error == "runtime") return false;
    // The output folders are the tool's own convention; resolve them once so the
    // page can show them even when the tool itself is not installed yet.
    impl_->locations = platform::windows::ExternalToolOutputLocations();
    impl_->LoadPreferences();
    // Resolve once: the tool may be installed while Lume is closed, so a later
    // launch re-checks rather than caching a negative result forever.
    if (impl_->executable.empty()) {
        wchar_t buffer[32768]{};
        const auto length = GetModuleFileNameW(nullptr, buffer, 32768);
        if (length && length < 32768) {
            const auto directory = std::filesystem::path(std::wstring(buffer, length)).parent_path().wstring();
            impl_->executable = platform::windows::DiscoverExternalTool(external_tools::Tool::SnowAir, directory);
        }
    }
    // Register the saved shortcuts now that the session window exists. A missing
    // combination is reported in State() instead of blocking startup: another
    // program may hold it, and that is the user's call to resolve.
    if (impl_->window) impl_->shortcut.Start(impl_->window, impl_->savedShortcuts);
    return true;
}

void ExternalToolsSession::InvokeShortcut(std::size_t slot) {
    if (impl_->stopped) return;
    // The shortcut always launches its own mode, even when the page has never
    // been opened this session.
    const auto mode = platform::windows::ExternalToolShortcut::SlotMode(slot);
    if (mode != external_tools::Mode::None) impl_->Handle(mode);
}

std::optional<std::wstring> ExternalToolsSession::HandlePage(ui::PageCommand command) {
    // The two reveal commands are not launches, so they are matched first.
    if (command == ui::PageCommand::ExternalToolOpenCaptures) return impl_->OpenOutput(false);
    if (command == ui::PageCommand::ExternalToolOpenRecordings) return impl_->OpenOutput(true);
    const auto mode = ModeFor(command);
    if (!mode) return std::nullopt;
    return impl_->Handle(*mode);
}

std::optional<std::wstring> ExternalToolsSession::HandleMessage(std::wstring_view message) {
    // The page sends {"version":1,"scope":"external-tools","action":"run","mode":"long"},
    // or action "open" with a target, or action "shortcut" with code and mode.
    // Parsing it here keeps the flat PageCommand enum from growing a variant per
    // mode as the tool gains more entry points.
    const auto value = nlohmann::json::parse(message, nullptr, false);
    // 与页面其它 JSON 协议一致：用 scope 标识归属，不是 type。
    if (!value.is_object() || value.value("scope", std::string{}) != "external-tools") return std::nullopt;
    const auto action = value.value("action", std::string{});
    if (action == "open") {
        const auto target = value.value("target", std::string{});
        if (target == "captures") return impl_->OpenOutput(false);
        if (target == "recordings") return impl_->OpenOutput(true);
        return std::nullopt;
    }
    // {"action":"shortcut","mode":"capture","code":1234}; code 0 clears that
    // mode's shortcut. Each mode has its own key.
    if (action == "shortcut") {
        const auto modeText = value.find("mode");
        if (modeText == value.end() || !modeText->is_string()) return std::nullopt;
        const auto mode = external_tools::ParseMode(modeText->get<std::string>());
        if (!mode) return std::nullopt;
        const auto code = value.find("code");
        // nlohmann 把普通正整数解析成 signed，is_number_unsigned() 会是 false，
        // 所以必须用 is_number_integer() 再自己判范围。
        if (code == value.end() || !code->is_number_integer() || !code->is_number()) return std::nullopt;
        const auto raw = code->get<std::int64_t>();
        if (raw < 0 || raw > 0xffff) return std::nullopt;
        return impl_->SetShortcut(*mode, static_cast<unsigned>(raw));
    }
    if (action != "run") return std::nullopt;
    const auto mode = external_tools::ParseMode(value.value("mode", std::string{}));
    if (!mode) return std::nullopt;
    return impl_->Handle(*mode);
}

std::wstring ExternalToolsSession::State() const { return impl_->State(); }
bool ExternalToolsSession::Running() const { return impl_->running; }
bool ExternalToolsSession::Shutdown() { return impl_->Shutdown(); }

}  // namespace lume::shell
