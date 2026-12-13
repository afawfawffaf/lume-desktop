#pragma once
#include "core/external_tools/external_tool.h"
#include <atomic>
#include <memory>
#include <string>

namespace lume::platform::windows {

// Finds an installed external tool. Returns an empty string when nothing is
// installed: that is the normal state, not an error, so callers report the
// feature as unavailable instead of failing a startup check.
std::wstring DiscoverExternalTool(external_tools::Tool, const std::wstring& applicationDirectory);

// True when the path is an existing regular file carrying the expected name.
bool ExternalToolInstalled(const std::wstring& executable);

// Resolves where the tool saves its output: <Pictures>\SnowAir and
// <Videos>\SnowAir, which is the tool's own convention. Lume never changes it;
// the directory is reported so the page can show it and offer to open it.
external_tools::OutputLocations ExternalToolOutputLocations();

// Opens one of those directories in Explorer, creating it first when the tool
// has not written anything yet. Returns false when the path cannot be resolved.
bool OpenExternalToolDirectory(const std::wstring& directory);

// Runs one tool to completion and waits for it. Deliberately synchronous and
// one-shot: the child is a disposable process with a deadline, and Lume never
// keeps it resident, registers its hotkeys or shares its clipboard history.
//
// Cancellation is observed through the same atomic the taskbar worker uses, so
// shutdown can abandon a launch without waiting for the deadline.
class ExternalToolProcess final {
public:
    explicit ExternalToolProcess(const std::atomic_bool& cancel);
    ~ExternalToolProcess();
    ExternalToolProcess(const ExternalToolProcess&) = delete;
    ExternalToolProcess& operator=(const ExternalToolProcess&) = delete;

    external_tools::Result Run(const external_tools::Request&);
    // True while a launch is in flight.
    bool Running() const;
    // Requests termination of the current child, if any. Safe from any thread.
    void RequestStop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
