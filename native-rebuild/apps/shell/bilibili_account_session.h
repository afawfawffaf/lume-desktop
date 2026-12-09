#pragma once
#include "platform/windows/music_providers/bilibili_account.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace lume::shell {

// Bilibili MV sign-in state, as the page renders it. The cookie itself never
// leaves this object: the page only ever learns whether an account is present and
// what quality it unlocks.
struct BilibiliAccountState {
    // "signed-out", "waiting" (showing a code), "scanned", "signed-in", "expired",
    // "failed".
    std::string status = "signed-out";
    // The URL to encode into a QR image, non-empty only while a code is pending.
    std::string qrUrl;
    // Numeric account id once signed in; empty otherwise.
    std::string userId;
    // Highest qn this account can reach: 32 anonymous, 80 signed in.
    int qualityCap = 32;
    // Why the last attempt failed; bounded, page-safe, never a token.
    std::string detail;
};

struct BilibiliAccountOptions {
    // File store root; the credential file lands beside the provider ones.
    std::filesystem::path credentialRoot;
    bool verification = false;
    // Injected network so tests never touch Bilibili.
    music::mv::Exchange exchange;
    std::function<void()> wake;
    // How often the worker polls a pending code.
    std::chrono::milliseconds pollInterval{2000};
    // How long a code stays valid; Bilibili's own limit is three minutes.
    std::chrono::milliseconds qrLifetime{180000};
};

// Owns the QR sign-in flow and the stored session. One account, no catalog: this
// exists so an MV can be fetched at a higher quality than anonymous allows.
class BilibiliAccountSession final {
public:
    explicit BilibiliAccountSession(BilibiliAccountOptions);
    ~BilibiliAccountSession();
    BilibiliAccountSession(const BilibiliAccountSession&) = delete;
    BilibiliAccountSession& operator=(const BilibiliAccountSession&) = delete;

    // Loads any stored session. Call once at construction time from the shell.
    void Start();
    // Begins a new QR sign-in, replacing any pending one.
    void Begin();
    // Abandons a pending code; a signed-in session is left alone.
    void Cancel();
    // Drops the stored session and the credential file.
    void SignOut();

    // What the page renders.
    BilibiliAccountState State() const;
    // The cookie header for a signed-in session, empty when anonymous. Callers
    // pass this straight to MvOptions::cookie and must not log or store it.
    std::string CookieHeader() const;

    // Worker finished something; the shell calls this from its wake handler.
    // Returns true when the state changed.
    bool Drain();
    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
