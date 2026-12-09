#include "core/ui/bilibili_account_protocol.h"

#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cstdint>
#include <string>

namespace lume::ui {
namespace {

using Json = nlohmann::json;
constexpr std::size_t kMaxCommandChars = 512;

// UTF-16 -> UTF-8. Command frames are ASCII end to end, but the page is the one
// that writes them, so a real conversion keeps a stray non-ASCII byte from being
// silently mangled into a valid-looking key.
std::string Narrow(std::wstring_view text) {
    std::string out;
    out.reserve(text.size());
    for (const wchar_t c : text) {
        if (c > 0x7F) return {};
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::wstring Widen(const std::string& text) {
    std::wstring out;
    out.reserve(text.size());
    for (const char c : text) out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

std::wstring EncodeBilibiliAccountState(const BilibiliAccountStateFields& state) {
    Json json;
    json["version"] = 1;
    json["type"] = "bilibili-account-state";
    json["status"] = state.status;
    // The URL a QR encodes. Not a credential: it is scannable by design and
    // expires with the code.
    json["qrUrl"] = state.qrUrl;
    json["userId"] = state.userId;
    json["qualityCap"] = state.qualityCap;
    json["detail"] = state.detail;
    return Widen(json.dump());
}

bool ParseBilibiliAccountCommand(std::wstring_view input, BilibiliAccountCommand& command) {
    command = BilibiliAccountCommand{};
    if (input.empty() || input.size() > kMaxCommandChars) return false;
    try {
        const auto text = Narrow(input);
        if (text.empty()) return false;
        const auto json = Json::parse(text);
        if (!json.is_object()) return false;
        if (!json.contains("version") || !json.at("version").is_number_integer() ||
            json.at("version") != 1) return false;
        if (!json.contains("scope") || json.at("scope") != "bilibili-account") return false;
        if (!json.contains("action") || !json.at("action").is_string()) return false;
        const auto& action = json.at("action").get_ref<const std::string&>();
        constexpr std::size_t kFixedFields = 3;  // version, scope, action
        const auto exactFields = [&](std::size_t own) { return json.size() == kFixedFields + own; };
        if (action == "begin") {
            if (!exactFields(0)) return false;
            command.begin = true;
            return true;
        }
        if (action == "cancel") {
            if (!exactFields(0)) return false;
            command.cancel = true;
            return true;
        }
        if (action == "signOut") {
            if (!exactFields(0)) return false;
            command.signOut = true;
            return true;
        }
        // Quality only accepts the ceilings the page offers. The list follows
        // Bilibili's own qn codes so a 4K/HDR upload stays reachable; a free-form
        // value would let the page ask for something the account cannot play.
        if (action == "setQuality") {
            if (!json.contains("value") || !json.at("value").is_number_integer()) return false;
            if (!exactFields(1)) return false;
            const auto value = json.at("value").get<int>();
            if (value != 32 && value != 64 && value != 80 && value != 112 &&
                value != 116 && value != 120 && value != 125 && value != 127) return false;
            command.setQuality = true;
            command.quality = value;
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

}  // namespace lume::ui
