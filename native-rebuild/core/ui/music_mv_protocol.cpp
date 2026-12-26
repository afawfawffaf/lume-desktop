#include "core/ui/music_mv_protocol.h"

#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace lume::ui {
using Json = nlohmann::json;

namespace {

constexpr std::size_t kMaxCommandChars = 512;

// UTF-8 -> UTF-16 without Win32, so core stays platform-independent. The title
// and author are Chinese, so a byte-per-char widening would corrupt them.
std::wstring ToWide(std::string_view text) {
    std::wstring wide;
    wide.reserve(text.size());
    std::size_t index = 0;
    const auto invalid = [&] {
        wide.push_back(static_cast<wchar_t>(0xFFFD));
        ++index;
    };
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        if (lead < 0x80) { wide.push_back(static_cast<wchar_t>(lead)); ++index; continue; }
        int extra = 0;
        std::uint32_t code = 0;
        if ((lead & 0xE0) == 0xC0) { extra = 1; code = lead & 0x1F; }
        else if ((lead & 0xF0) == 0xE0) { extra = 2; code = lead & 0x0F; }
        else if ((lead & 0xF8) == 0xF0) { extra = 3; code = lead & 0x07; }
        else { invalid(); continue; }
        if (index + static_cast<std::size_t>(extra) >= text.size()) { invalid(); continue; }
        bool ok = true;
        for (int step = 1; step <= extra; ++step) {
            const auto next = static_cast<unsigned char>(text[index + static_cast<std::size_t>(step)]);
            if ((next & 0xC0) != 0x80) { ok = false; break; }
            code = (code << 6) | (next & 0x3F);
        }
        if (!ok) { invalid(); continue; }
        index += static_cast<std::size_t>(extra) + 1;
        if (code >= 0xD800 && code <= 0xDFFF) { wide.push_back(static_cast<wchar_t>(0xFFFD)); continue; }
        if (code <= 0xFFFF) {
            wide.push_back(static_cast<wchar_t>(code));
        } else {
            // Astral plane: a surrogate pair, as UTF-16 requires.
            const auto value = code - 0x10000;
            wide.push_back(static_cast<wchar_t>(0xD800 + (value >> 10)));
            wide.push_back(static_cast<wchar_t>(0xDC00 + (value & 0x3FF)));
        }
    }
    return wide;
}

}  // namespace

// UTF-16 -> UTF-8 without Win32, the counterpart of ToWide above. Command frames
// arrive as UTF-16 and their `value` carries user text (usually Chinese), so this
// must be a real conversion rather than the byte-per-char narrowing it replaces.
std::string ToUtf8(std::wstring_view text) {
    std::string out;
    out.reserve(text.size());
    const auto append = [&out](std::uint32_t code) {
        if (code <= 0x7F) {
            out.push_back(static_cast<char>(code));
        } else if (code <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    };
    for (std::size_t index = 0; index < text.size(); ++index) {
        const auto unit = static_cast<std::uint32_t>(static_cast<std::uint16_t>(text[index]));
        if (unit >= 0xD800 && unit <= 0xDBFF && index + 1 < text.size()) {
            const auto low = static_cast<std::uint32_t>(static_cast<std::uint16_t>(text[index + 1]));
            if (low >= 0xDC00 && low <= 0xDFFF) {
                append(0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
                ++index;
                continue;
            }
        }
        // A lone surrogate cannot be encoded; substitute rather than corrupt.
        append(unit >= 0xD800 && unit <= 0xDFFF ? 0xFFFD : unit);
    }
    return out;
}

std::wstring EncodeMusicMvState(const music::MusicMvState& state) {
    Json json;
    json["version"] = 1;
    json["type"] = "music-mv-state";
    json["enabled"] = state.enabled;
    json["active"] = state.active;
    // The URL is a loopback lease from the media server, never a CDN URL.
    json["url"] = state.url;
    json["bvid"] = state.bvid;
    json["title"] = state.title;
    json["author"] = state.author;
    json["width"] = state.width;
    json["height"] = state.height;
    json["offset"] = state.offset;
    json["status"] = state.status;
    json["detail"] = state.detail;
    json["mode"] = state.mode == "window" ? "window" : "background";
    // Independent-background state, so the menu can show "已锁定 晴天" and offer
    // the matching action.
    json["pinsCurrent"] = state.pinsCurrent;
    json["pinKind"] = state.pinKind;
    json["pinQuery"] = state.pinQuery;
    // 本 fork：当前歌曲是否记住了手选 MV（用于显示"恢复自动匹配"）。
    json["manualMv"] = state.manualMv;
    // Candidates for the picker. Pushed only when the list changes, so a position
    // tick does not resend a few hundred bytes of titles every frame.
    Json choices = Json::array();
    for (const auto& choice : state.choices) {
        choices.push_back(Json{{"bvid", choice.bvid},
                               {"title", choice.title},
                               {"author", choice.author},
                               // The page loads this through the shell's image
                               // proxy, never directly from Bilibili.
                               {"cover", choice.cover},
                               {"plays", choice.plays},
                               {"duration", choice.duration}});
    }
    json["choices"] = std::move(choices);
    json["choicesRevision"] = state.choicesRevision;
    // The floating window is a shell-level fact, not part of the resolve state,
    // but the pages need it to show the right verb on their own menu row.
    json["floating"] = state.floating;
    // Transport state. The floating window has no other frame carrying it, so the
    // picture there would keep playing through a pause without this.
    json["playing"] = state.playing;
    json["position"] = state.position;
    return ToWide(json.dump());
}

bool ParseMusicMvCommand(std::wstring_view input, MusicMvCommand& command) {
    if (input.empty() || input.size() > kMaxCommandChars) return false;
    // Reset first: a rejected frame must never leave a previous command's fields
    // in place for the caller to act on.
    command = MusicMvCommand{};
    // Re-encode the UTF-16 frame to UTF-8 before parsing: the search text is user
    // input and usually Chinese, so a byte-per-char narrowing would corrupt it.
    // (Before the picker existed every accepted value was ASCII, which is why this
    // used to be a plain narrow cast -- now it must be a real conversion.)
    try {
        std::string text = ToUtf8(input);
        const auto json = Json::parse(text);
        if (!json.is_object()) return false;
        if (!json.contains("version") || !json.at("version").is_number_integer() ||
            json.at("version") != 1) return false;
        // Two surfaces, two wire shapes: the music view posts through the shared
        // bridge, which tags the frame with `scope`; the desktop card posts
        // straight to the webview and tags it with `type`. Accept either, and
        // require exactly one so a malformed frame cannot claim both.
        const auto hasScope = json.contains("scope") && json.at("scope") == "music-mv";
        const auto hasType = json.contains("type") && json.at("type") == "music-mv";
        if (hasScope == hasType) return false;
        if (!json.contains("action") || !json.at("action").is_string()) return false;
        const auto& action = json.at("action").get_ref<const std::string&>();

        // Every accepted frame is version + tag + action plus its own fields; an
        // extra field is a malformed frame, not an extension point.
        constexpr std::size_t kFixedFields = 3;  // version, tag, action
        const auto exactFields = [&](std::size_t own) { return json.size() == kFixedFields + own; };

        if (action == "setEnabled") {
            if (!json.contains("value") || !json.at("value").is_boolean()) return false;
            if (!exactFields(1)) return false;
            command.setEnabled = true;
            command.enabled = json.at("value").get<bool>();
            return true;
        }
        if (action == "setMode") {
            if (!json.contains("value") || !json.at("value").is_string()) return false;
            if (!exactFields(1)) return false;
            const auto& value = json.at("value").get_ref<const std::string&>();
            if (value != "background" && value != "window") return false;
            command.mode = value;
            return true;
        }
        // Independent-background control. `pin` freezes the current video,
        // `unpin` releases it, and `pinQuery` locks an unrelated search instead.
        if (action == "pin") {
            if (!exactFields(0)) return false;
            command.pin = true;
            return true;
        }
        if (action == "unpin") {
            if (!exactFields(0)) return false;
            command.unpin = true;
            return true;
        }
        if (action == "clearManual") {
            if (!exactFields(0)) return false;
            command.clearManual = true;
            return true;
        }
        if (action == "pinQuery") {
            if (!json.contains("value") || !json.at("value").is_string()) return false;
            if (!exactFields(1)) return false;
            const auto& value = json.at("value").get_ref<const std::string&>();
            if (value.empty() || value.size() > 256) return false;
            command.pinQuery = true;
            command.query = value;
            return true;
        }
        // Detaching the picture into its own window. Both verbs carry no value:
        // the shell decides the resulting state, and the next frame reports it.
        if (action == "floatOn") {
            if (!exactFields(0)) return false;
            command.floatOn = true;
            return true;
        }
        if (action == "floatOff") {
            if (!exactFields(0)) return false;
            command.floatOff = true;
            return true;
        }
        // The picker: list the hits for a query, then pin the one chosen.
        if (action == "searchCandidates") {
            if (!json.contains("value") || !json.at("value").is_string()) return false;
            if (!exactFields(1)) return false;
            const auto& value = json.at("value").get_ref<const std::string&>();
            if (value.empty() || value.size() > 256) return false;
            command.searchCandidates = true;
            command.query = value;
            return true;
        }
        if (action == "pinCandidate") {
            if (!json.contains("value") || !json.at("value").is_string()) return false;
            if (!exactFields(1)) return false;
            const auto& value = json.at("value").get_ref<const std::string&>();
            if (value.size() != 12 || value.compare(0, 2, "BV") != 0) return false;
            command.pinCandidate = true;
            command.query = value;
            return true;
        }
        if (action == "clearCandidates") {
            if (!exactFields(0)) return false;
            command.clearCandidates = true;
            return true;
        }
        // Alignment: a per-video correction, because each MV has its own intro.
        // Uploaded clips can sit 10-20s off, so the bound is generous.
        if (action == "setOffset") {
            if (!json.contains("value") || !json.at("value").is_number()) return false;
            if (!exactFields(1)) return false;
            const auto value = json.at("value").get<double>();
            if (!(value == value) || value < -60.0 || value > 60.0) return false;
            command.setOffset = true;
            command.offset = value;
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

bool ParseMusicMvWindowCommand(std::wstring_view input, MusicMvWindowCommand& command) {
    command = MusicMvWindowCommand{};
    if (input.empty() || input.size() > kMaxCommandChars) return false;
    if (std::any_of(input.begin(), input.end(), [](wchar_t c) { return c > 0x7F; })) return false;
    try {
        std::string text;
        text.reserve(input.size());
        for (const wchar_t c : input) text.push_back(static_cast<char>(c));
        const auto json = Json::parse(text);
        if (!json.is_object()) return false;
        if (!json.contains("version") || !json.at("version").is_number_integer() ||
            json.at("version") != 1) return false;
        if (!json.contains("type") || json.at("type") != "music-mv-window") return false;
        if (!json.contains("action") || !json.at("action").is_string()) return false;
        const auto& action = json.at("action").get_ref<const std::string&>();
        constexpr std::size_t kFixedFields = 3;  // version, type, action
        const auto exactFields = [&](std::size_t own) { return json.size() == kFixedFields + own; };
        if (action == "drag") {
            if (!exactFields(0)) return false;
            command.drag = true;
            return true;
        }
        if (action == "close") {
            if (!exactFields(0)) return false;
            command.close = true;
            return true;
        }
        if (action == "size") {
            if (!exactFields(0)) return false;
            command.size = true;
            return true;
        }
        if (action == "pin") {
            if (!json.contains("value") || !json.at("value").is_boolean()) return false;
            if (!exactFields(1)) return false;
            command.pin = true;
            command.pinned = json.at("value").get<bool>();
            return true;
        }
        // `ready` asks for the current frame: the shell may open this window after
        // the MV was already playing, so the page cannot wait for the next push.
        if (action == "ready") {
            if (!exactFields(0)) return false;
            command.ready = true;
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

}  // namespace lume::ui
