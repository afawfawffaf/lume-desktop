#pragma once

#include <string>

namespace lume::platform::windows {

// Debug-only switches read from this process's own command line.
//
// These exist so a developer can attach DevTools to a running shell without
// rebuilding it: the shell is normally sealed against inspection, and the page
// console is the only place some failures show up. They are read once, never
// persisted, and have no effect unless explicitly passed.
namespace debug_switches {

// `--remote-debugging-port=NNNN` -> NNNN. Zero when absent or out of range.
// WebView2 turns this into `--remote-debugging-port=NNNN` on its browser
// process, which exposes the DevTools JSON endpoint on 127.0.0.1:NNNN.
int RemoteDebuggingPort();

// The full browser-arguments string for a host that wants it, or empty when no
// debug switch was passed.
std::wstring AdditionalBrowserArguments();

}  // namespace debug_switches

}  // namespace lume::platform::windows
