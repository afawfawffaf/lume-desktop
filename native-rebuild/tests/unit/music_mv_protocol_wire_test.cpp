// Checks the MV command parser and state encoder against the exact frames the
// two pages send, so a wiring mistake shows up here instead of in the app.

#include "core/ui/music_mv_protocol.h"
#include "apps/shell/music_mv_session.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

using lume::ui::MusicMvCommand;
using lume::ui::ParseMusicMvCommand;
using lume::ui::EncodeMusicMvState;

void Expect(bool condition, const char* label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    // --- the card's two frames, verbatim: it posts straight to the webview and
    // tags them with `type`.
    {
        MusicMvCommand command;
        Expect(ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setEnabled","value":true})", command),
               "card setEnabled parses");
        Expect(command.setEnabled && command.enabled, "card enables");

        Expect(ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setEnabled","value":false})", command),
               "card disable parses");
        Expect(command.setEnabled && !command.enabled, "card disables");

        Expect(ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setMode","value":"window"})", command),
               "card setMode parses");
        if (!command.setEnabled && command.mode != "window") {
            std::cerr << "  parsed mode='" << command.mode << "' setEnabled=" << command.setEnabled << '\n';
        }
        Expect(!command.setEnabled && command.mode == "window", "card picks window");

        Expect(ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setMode","value":"background"})", command),
               "card background parses");
        Expect(command.mode == "background", "card picks background");
    }

    // --- the music view posts through the shared bridge, which tags the frame
    // with `scope` and no `type` at all. This was the wiring bug: the parser used
    // to demand `type`, so every click in the app was dropped.
    {
        MusicMvCommand command;
        Expect(ParseMusicMvCommand(LR"({"version":1,"scope":"music-mv","action":"setEnabled","value":true})", command),
               "bridge setEnabled parses");
        Expect(command.setEnabled && command.enabled, "bridge enables");

        Expect(ParseMusicMvCommand(LR"({"version":1,"scope":"music-mv","action":"setMode","value":"window"})", command),
               "bridge setMode parses");
        Expect(!command.setEnabled && command.mode == "window", "bridge picks window");
    }

    // --- the music page's transport wraps it differently: send() spreads fields,
    // so the action arrives as the scope-less form the view builds.
    {
        MusicMvCommand command;
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-view","action":"set-mv-enabled"})", command),
               "unknown type is rejected");
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setMode","value":"fullscreen"})", command),
               "unknown mode is rejected");
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"setEnabled","value":"yes"})", command),
               "non-boolean value is rejected");
        Expect(!ParseMusicMvCommand(LR"({"version":2,"type":"music-mv","action":"setEnabled","value":true})", command),
               "wrong version is rejected");
        Expect(!ParseMusicMvCommand(L"", command), "empty is rejected");
        Expect(!ParseMusicMvCommand(L"not json", command), "garbage is rejected");
    }

    // --- the state frame the shell sends back.
    {
        lume::shell::MusicMvState state;
        state.enabled = true;
        state.active = true;
        state.status = "ready";
        state.mode = "window";
        state.url = "http://127.0.0.1:5000/abc/media.mp4";
        state.title = "\xE6\x99\xB4\xE5\xA4\xA9";  // 晴天, UTF-8
        state.width = 852;
        state.height = 480;
        const auto message = EncodeMusicMvState(state);
        // Compare as UTF-16: the frame is a wide string, and narrowing it back to
        // bytes would truncate every non-Latin code unit rather than test it.
        const auto has = [&](const std::wstring& needle) {
            return message.find(needle) != std::wstring::npos;
        };
        Expect(has(L"\"type\":\"music-mv-state\""), "state names its type");
        Expect(has(L"\"enabled\":true"), "state carries enabled");
        Expect(has(L"\"mode\":\"window\""), "state carries mode");
        Expect(has(L"\"url\":\"http://127.0.0.1:5000/abc/media.mp4\""), "state carries the loopback url");
        // The title must arrive as the two CJK code points, not mojibake.
        Expect(has(L"\u6674\u5929"), "state keeps the Chinese title");
        Expect(message.find(static_cast<wchar_t>(0xFFFD)) == std::wstring::npos,
               "no replacement characters in the title");
    }

    // --- a disabled state still names its mode so the menu can label it.
    {
        lume::shell::MusicMvState state;
        const auto message = EncodeMusicMvState(state);
        const auto has = [&](const std::wstring& needle) {
            return message.find(needle) != std::wstring::npos;
        };
        Expect(has(L"\"enabled\":false"), "disabled state encodes");
        Expect(has(L"\"mode\":\"background\""), "disabled state defaults to background");
    }

    // --- independent background: the three new verbs, in both wire shapes.
    {
        MusicMvCommand command;
        Expect(ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"pin"})", command),
               "card pin parses");
        Expect(command.pin && !command.unpin && !command.setEnabled, "card pins");

        Expect(ParseMusicMvCommand(LR"({"version":1,"scope":"music-mv","action":"unpin"})", command),
               "bridge unpin parses");
        Expect(command.unpin && !command.pin, "bridge unpins");

        Expect(ParseMusicMvCommand(
            LR"({"version":1,"type":"music-mv","action":"pinQuery","value":"City of Stars"})", command),
            "pinQuery parses");
        Expect(command.pinQuery && command.query == "City of Stars", "pinQuery keeps the text");

        // A query pin is a network request, so its text is bounded and non-empty.
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"pinQuery","value":""})", command),
               "empty pinQuery rejected");
        Expect(!ParseMusicMvCommand(
            L"{\"version\":1,\"type\":\"music-mv\",\"action\":\"pinQuery\",\"value\":\"" +
                std::wstring(300, L'a') + L"\"}", command),
            "oversized pinQuery rejected");
        // pin/unpin carry no value at all.
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"pin","value":true})", command),
               "pin with a value is rejected");
    }

    // --- an unknown action must not fall through to any of the known ones.
    {
        MusicMvCommand command;
        Expect(!ParseMusicMvCommand(LR"({"version":1,"type":"music-mv","action":"pinAll"})", command),
               "unknown action rejected");
        Expect(!command.pin && !command.unpin, "rejected frame leaves the command empty");
    }

    std::cout << "mv protocol passed\n";
    return 0;
}
