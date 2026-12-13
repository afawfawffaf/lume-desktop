#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// External tools are third-party programs Lume drives as disposable child
// processes: it launches one, waits for it, and reads what it produced. Nothing
// is injected, hooked or hosted, so a crash or a hung UI stays inside that
// process. SnowAir (轻雪) is the first one, used for the capabilities Lume does
// not implement itself (screen recording, long screenshots, local OCR).
//
// This file stays free of Win32: it decides *what* to ask for and how to spell
// it. platform/windows/external_tools owns discovery and process control.
namespace lume::external_tools {

// Which external tool. Kept separate from the mode so a second tool can reuse
// the same launcher without touching the call sites.
enum class Tool { SnowAir };

// What to ask for. The values mirror SnowAir's own --enter= vocabulary; None
// means "just start it" (no capture session).
enum class Mode {
    None,
    Capture,   // region screenshot with the annotation overlay
    Pin,       // pin a region on screen (贴图)
    Long,      // scrolling long screenshot (长截图)
    Video,     // screen recording, GIF or MP4
    Ocr,       // text recognition over a region
    Demo,      // presentation canvas (演示)
    Edit,      // image editor, no capture session
    Qr         // QR code recognition
};

const char* ModeName(Mode) noexcept;
// Parses the same spelling used on the command line ("long", "video", ...).
std::optional<Mode> ParseMode(std::string_view) noexcept;

// What a launch needs and what it may change.
struct Request {
    Tool tool = Tool::SnowAir;
    Mode mode = Mode::None;
    std::wstring executable;       // absolute path to SnowAir.exe
    std::wstring workingDirectory; // usually the executable's directory
    // SnowAir ends the session itself; the deadline only bounds a hung child.
    std::uint32_t timeoutMs = 120000;
};

enum class Error {
    None,
    NotConfigured,    // no executable path was ever supplied
    MissingExecutable,
    Launch,           // CreateProcess failed
    Busy,             // one launch is already in flight
    TimedOut,         // the process outlived the deadline and was terminated
    ExitedNonZero,
    Cancelled
};

const char* ErrorName(Error) noexcept;

struct Result {
    Error error = Error::None;
    std::uint32_t exitCode = 0;
    // True only when the child was observed to exit on its own before the
    // deadline. A terminated child reports false even with exitCode 0.
    bool completed = false;
};

// Builds the exact command line. Kept pure so the flag spelling is testable
// without launching anything: every launch must pass --auto-quit=true so the
// child never takes the single-instance path (which would pop its settings
// window in front of the user instead of capturing).
std::wstring BuildCommandLine(const Request&);

// QuoteArgument follows the MSVC/CommandLineToArgvW rules so a path with
// spaces or a trailing backslash survives.
std::wstring QuoteArgument(std::wstring_view);

// Where the tool writes what it produces. Lume only displays this and offers to
// open it: the tool owns its own output settings (it has a full Output page),
// and two programs writing one configuration would fight over it.
struct OutputLocations {
    // Absolute directory for still captures, e.g. <Pictures>\SnowAir.
    std::wstring captures;
    // Absolute directory for recordings, e.g. <Videos>\SnowAir.
    std::wstring recordings;
};

// True when both paths are absolute. The page only offers "open" for a
// directory that can actually be resolved.
bool Valid(const OutputLocations&) noexcept;

}  // namespace lume::external_tools
