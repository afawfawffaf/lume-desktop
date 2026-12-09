#pragma once
#include <string>
#include <string_view>

namespace lume::ui {

// The wire shape of the Bilibili sign-in state. Declared here as plain fields
// rather than borrowing the session type: core must stay platform-independent, and
// the shell fills one of these from its own state.
struct BilibiliAccountStateFields {
    std::string status;
    std::string qrUrl;
    std::string userId;
    int qualityCap = 32;
    std::string detail;
};

// Builds the `bilibili-account-state` frame. The cookie never appears here: the
// page only learns whether an account exists and what quality it unlocks.
std::wstring EncodeBilibiliAccountState(const BilibiliAccountStateFields&);

// Commands from the page: begin a QR sign-in, abandon it, or sign out.
struct BilibiliAccountCommand {
    bool begin = false;
    bool cancel = false;
    bool signOut = false;
    // Quality ceiling the user picked: 32 (480P), 64 (720P) or 80 (1080P).
    bool setQuality = false;
    int quality = 0;
};
bool ParseBilibiliAccountCommand(std::wstring_view, BilibiliAccountCommand&);

}  // namespace lume::ui
