#pragma once
#include "core/external_tools/external_tool.h"
#include "core/ui/page_bridge.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lume::shell {

// Drives third-party tools Lume does not implement itself. The session owns no
// resident process: a launch is a one-shot child with a deadline, so an
// uninstalled tool simply reports unavailable and a crashed one cannot take
// Lume down with it.
//
// It deliberately does not register hotkeys, install a clipboard listener or
// start the tool at boot: the tool the user already has installed stays in
// charge of those, and Lume only asks for a capability on demand.
class ExternalToolsSession final {
public:
    using Notify = std::function<void(const std::wstring&, bool)>;
    // Launches one tool and returns when it finished. Injectable so the session
    // is testable without a real child process.
    using Launcher = std::function<external_tools::Result(const external_tools::Request&)>;

    ExternalToolsSession(HINSTANCE, Notify, std::wstring executable = {}, Launcher launcher = {});
    ~ExternalToolsSession();

    // Resolves the executable once at startup. Returns false only when the
    // session could not create its message window; a missing tool is not a
    // failure, it is reported as unavailable in State().
    bool Restore();
    // Runs the requested mode. Returns the state message to post back to the
    // page so the UI reflects the outcome without polling.
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    std::optional<std::wstring> HandleMessage(std::wstring_view);
    // Delivered by the session window when a global shortcut fires: launches
    // that slot's mode without the user opening Lume first.
    void InvokeShortcut(std::size_t slot);
    std::wstring State() const;
    // True while a launch is in flight.
    bool Running() const;
    bool Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
