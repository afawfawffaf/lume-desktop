// The external-tool launch contract, checked without starting anything: the
// exact flags a child receives, how a path with spaces survives quoting, and
// which command-line spellings map to which mode. Everything that can go
// subtly wrong here (a missing --auto-quit, an unescaped quote) fails silently
// at runtime — the child either pops its settings window or never starts.
#include "core/external_tools/external_tool.h"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace lume::external_tools;

namespace {
void Expect(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

bool Contains(const std::wstring& text, const wchar_t* needle) {
    return text.find(needle) != std::wstring::npos;
}
}  // namespace

int main() {
    {
        // Every launch must bypass SnowAir's single-instance path. Without this
        // flag a second launch opens its settings window in front of the user
        // instead of running the requested session.
        Request request;
        request.executable = L"C:\\Apps\\SnowAir\\SnowAir.exe";
        const auto command = BuildCommandLine(request);
        Expect(Contains(command, L"--auto-quit=true"), "缺少 --auto-quit=true");
        // Mode::None means "just start it": no --enter at all.
        Expect(!Contains(command, L"--enter"), "None 模式不应带 --enter");
    }
    {
        // Each mode maps to the tool's own spelling, so the two programs cannot
        // drift into different vocabularies.
        const struct { Mode mode; const wchar_t* flag; } cases[] = {
            {Mode::Capture, L"--enter=capture"},
            {Mode::Pin, L"--enter=pin"},
            {Mode::Long, L"--enter=long"},
            {Mode::Video, L"--enter=video"},
            {Mode::Ocr, L"--enter=ocr"},
            {Mode::Demo, L"--enter=demo"},
            {Mode::Edit, L"--enter=edit"},
            {Mode::Qr, L"--enter=qr"},
        };
        for (const auto& item : cases) {
            Request request;
            request.executable = L"C:\\SnowAir.exe";
            request.mode = item.mode;
            const auto command = BuildCommandLine(request);
            Expect(Contains(command, item.flag), "模式参数拼写不符");
            // The mode must never replace the mandatory flag.
            Expect(Contains(command, L"--auto-quit=true"), "带模式时丢了 --auto-quit=true");
        }
    }
    {
        // A path with spaces has to stay one argument, or CreateProcess splits
        // it and the launch fails with "file not found".
        const auto quoted = QuoteArgument(L"C:\\Program Files\\SnowAir\\SnowAir.exe");
        Expect(quoted == L"\"C:\\Program Files\\SnowAir\\SnowAir.exe\"", "带空格的路径未被完整引用");
    }
    {
        // A trailing backslash before the closing quote would escape it and
        // swallow the rest of the command line; it must be doubled.
        const auto quoted = QuoteArgument(L"C:\\SnowAir\\");
        Expect(quoted == L"\"C:\\SnowAir\\\\\"", "结尾反斜杠未转义");
    }
    {
        // An embedded quote must be escaped, not passed through.
        const auto quoted = QuoteArgument(L"C:\\a\"b");
        Expect(quoted == L"\"C:\\a\\\"b\"", "内嵌引号未转义");
    }
    {
        // No executable means no command line at all: the caller reports
        // "not installed" instead of launching an empty path.
        Request request;
        Expect(BuildCommandLine(request).empty(), "空路径仍生成了命令行");
    }
    {
        // Parsing accepts the tool's aliases so the page and the command line
        // can use either spelling.
        Expect(ParseMode("long").has_value() && *ParseMode("long") == Mode::Long, "long 未解析");
        Expect(ParseMode("canvas").has_value() && *ParseMode("canvas") == Mode::Demo, "canvas 别名未解析");
        Expect(ParseMode("image").has_value() && *ParseMode("image") == Mode::Edit, "image 别名未解析");
        Expect(!ParseMode("nonsense").has_value(), "未知模式不应被接受");
        Expect(!ParseMode("").has_value(), "空串不应被接受");
    }
    {
        // ModeName and ParseMode must round-trip for every value, otherwise a
        // mode becomes unreachable from the message path.
        const Mode all[] = {Mode::Capture, Mode::Pin, Mode::Long, Mode::Video,
                            Mode::Ocr, Mode::Demo, Mode::Edit, Mode::Qr};
        for (const auto mode : all) {
            const auto name = ModeName(mode);
            Expect(name && *name, "模式名为空");
            const auto parsed = ParseMode(name);
            Expect(parsed.has_value() && *parsed == mode, "模式名与解析不互逆");
        }
        // None is the absence of a mode, never a parsable name.
        Expect(!ParseMode(ModeName(Mode::None)).has_value(), "None 不应被解析成模式");
    }
    {
        // Error names are what the page maps to user-facing text; an empty one
        // would render as a blank failure.
        const Error all[] = {Error::NotConfigured, Error::MissingExecutable, Error::Launch,
                             Error::Busy, Error::TimedOut, Error::ExitedNonZero, Error::Cancelled};
        for (const auto error : all) {
            const auto name = ErrorName(error);
            Expect(name && *name, "错误名为空");
        }
        // Success has no error text: the page checks for an empty string.
        Expect(ErrorName(Error::None)[0] == '\0', "None 应有空错误名");
    }
    std::cout << "external tool contract ok\n";
    return 0;
}
