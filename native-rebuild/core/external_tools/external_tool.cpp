#include "core/external_tools/external_tool.h"

namespace lume::external_tools {

const char* ModeName(Mode mode) noexcept {
    switch (mode) {
        case Mode::None: return "";
        case Mode::Capture: return "capture";
        case Mode::Pin: return "pin";
        case Mode::Long: return "long";
        case Mode::Video: return "video";
        case Mode::Ocr: return "ocr";
        case Mode::Demo: return "demo";
        case Mode::Edit: return "edit";
        case Mode::Qr: return "qr";
    }
    return "";
}

std::optional<Mode> ParseMode(std::string_view text) noexcept {
    // "image" and "canvas" are SnowAir's own aliases for the editor and the
    // demo canvas; accepting them keeps Lume's spelling identical to the tool's.
    if (text == "capture") return Mode::Capture;
    if (text == "pin") return Mode::Pin;
    if (text == "long") return Mode::Long;
    if (text == "video") return Mode::Video;
    if (text == "ocr") return Mode::Ocr;
    if (text == "demo" || text == "canvas") return Mode::Demo;
    if (text == "edit" || text == "image") return Mode::Edit;
    if (text == "qr") return Mode::Qr;
    return std::nullopt;
}

const char* ErrorName(Error error) noexcept {
    switch (error) {
        case Error::None: return "";
        case Error::NotConfigured: return "not-configured";
        case Error::MissingExecutable: return "missing-executable";
        case Error::Launch: return "launch";
        case Error::Busy: return "busy";
        case Error::TimedOut: return "timed-out";
        case Error::ExitedNonZero: return "exited-nonzero";
        case Error::Cancelled: return "cancelled";
    }
    return "launch";
}

std::wstring QuoteArgument(std::wstring_view value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto character : value) {
        if (character == L'\\') { ++slashes; continue; }
        // A backslash run before a quote must be doubled, and the quote itself
        // escaped; otherwise the run would consume it.
        if (character == L'"') result.append(slashes * 2 + 1, L'\\');
        else result.append(slashes, L'\\');
        result.push_back(character);
        slashes = 0;
    }
    // A trailing run would otherwise escape the closing quote.
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

std::wstring BuildCommandLine(const Request& request) {
    if (request.executable.empty()) return {};
    std::wstring command = QuoteArgument(request.executable);
    // Mandatory: without it SnowAir takes the single-instance path, which brings
    // up its settings window instead of running the requested session, and
    // interferes with a copy the user already has open.
    command += L" --auto-quit=true";
    if (const char* mode = ModeName(request.mode); mode && *mode) {
        command += L" --enter=";
        // The mode vocabulary is ASCII by construction; widening is exact.
        for (const char* c = mode; *c; ++c) command.push_back(static_cast<wchar_t>(*c));
    }
    return command;
}

bool Valid(const OutputLocations& locations) noexcept {
    const auto absolute = [](const std::wstring& path) {
        return path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    };
    return absolute(locations.captures) && absolute(locations.recordings);
}

}  // namespace lume::external_tools
