#include "apps/shell/bilibili_account_session.h"
#include "platform/windows/music_provider_credentials.h"
#include "platform/windows/music_providers/bilibili_mv.h"

#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <condition_variable>

namespace lume::shell {
namespace {

using Json = nlohmann::json;
using lume::music::mv::BilibiliSession;
using lume::music::mv::QrCode;

// The credential file's label. Kept distinct from the provider names so the two
// stores can never collide.
constexpr char kCredentialLabel[] = "bilibili-mv";
constexpr std::size_t kMaxCredentialBytes = 8 * 1024;
// What a signed-in account can reach. Bilibili's own qn for 8K; the shell clamps
// the user's selection against this, and the resolver falls back to whatever the
// video actually offers. Capping it at 1080P here made 4K/HDR uploads unreachable
// even though the request already asked for them.
constexpr int kSignedInQualityCap = 127;

std::int64_t NowUnix() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

Json EncodeSession(const BilibiliSession& session) {
    return Json{{"sessData", session.sessData},
                {"biliJct", session.biliJct},
                {"userId", session.userId},
                {"expiresAt", session.expiresAt}};
}

// Returns false when the stored record is unusable, which is treated as signed out
// rather than as an error: a corrupt file must not block the feature.
bool DecodeSession(const Json& value, BilibiliSession& session) {
    if (!value.is_object()) return false;
    if (!value.contains("sessData") || !value.at("sessData").is_string()) return false;
    if (!value.contains("userId") || !value.at("userId").is_string()) return false;
    session.sessData = value.at("sessData").get<std::string>();
    session.userId = value.at("userId").get<std::string>();
    if (value.contains("biliJct") && value.at("biliJct").is_string())
        session.biliJct = value.at("biliJct").get<std::string>();
    if (value.contains("expiresAt") && value.at("expiresAt").is_number_integer())
        session.expiresAt = value.at("expiresAt").get<std::int64_t>();
    return !session.Empty();
}

}  // namespace

struct BilibiliAccountSession::Impl {
    explicit Impl(BilibiliAccountOptions options) : options(std::move(options)) {}

    BilibiliAccountOptions options;
    mutable std::mutex mutex;
    std::condition_variable condition;
    std::thread worker;
    std::atomic<bool> stopping{false};
    // Bumped whenever a pending flow must be abandoned.
    std::uint64_t generation = 0;

    BilibiliAccountState state;
    BilibiliSession session;

    ~Impl() { Shutdown(); }

    void Notify() {
        if (options.wake) {
            try { options.wake(); } catch (...) {}
        }
    }

    void Worker(QrCode code, std::uint64_t ticket) {
        const auto deadline = std::chrono::steady_clock::now() + options.qrLifetime;
        for (;;) {
            if (stopping.load()) return;
            {
                std::unique_lock lock(mutex);
                // Wake early when cancelled, superseded or stopped.
                condition.wait_for(lock, options.pollInterval,
                    [this, ticket] { return stopping.load() || ticket != generation; });
                if (stopping.load() || ticket != generation) return;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                std::lock_guard lock(mutex);
                if (ticket != generation) return;
                state.status = "expired";
                state.qrUrl.clear();
                state.detail = "qr-expired";
                Notify();
                return;
            }
            const auto poll = lume::music::mv::PollQr(code.key, {}, options.exchange);
            if (stopping.load()) return;
            std::string savedCookie;
            {
                std::lock_guard lock(mutex);
                if (ticket != generation) return;
                switch (poll.state) {
                    case lume::music::mv::QrState::Waiting:
                        break;
                    case lume::music::mv::QrState::Scanned:
                        if (state.status != "scanned") {
                            state.status = "scanned";
                            Notify();
                        }
                        break;
                    case lume::music::mv::QrState::Expired:
                        state.status = "expired";
                        state.qrUrl.clear();
                        state.detail = "qr-expired";
                        Notify();
                        return;
                    case lume::music::mv::QrState::Confirmed: {
                        session = poll.session;
                        state.status = "signed-in";
                        state.qrUrl.clear();
                        state.userId = session.userId;
                        // The account's ceiling, not the user's choice: the shell
                        // clamps its own selection against this.
                        state.qualityCap = kSignedInQualityCap;
                        state.detail.clear();
                        Notify();
                        // Persist outside the lock: the store does file IO.
                        savedCookie = session.sessData;
                        break;
                    }
                    case lume::music::mv::QrState::Failed:
                        state.status = "failed";
                        state.qrUrl.clear();
                        state.detail = poll.detail.empty() ? "poll-failed" : poll.detail;
                        Notify();
                        return;
                }
                if (poll.state == lume::music::mv::QrState::Confirmed) break;
            }
        }
        // Reached only on confirmation; persist the session so the next launch
        // starts signed in.
        Persist();
    }

    void Persist() {
        Json encoded;
        {
            std::lock_guard lock(mutex);
            if (session.Empty()) return;
            encoded = EncodeSession(session);
        }
        try {
            music::auth::SaveCredentials(options.credentialRoot, std::string_view(kCredentialLabel), encoded);
        } catch (...) {
            // A failed write must not lose the in-memory session: the user is signed
            // in for this run either way.
        }
    }

    void LoadStored() {
        Json stored;
        try {
            stored = music::auth::LoadCredentials(options.credentialRoot, std::string_view(kCredentialLabel));
        } catch (...) {
            return;
        }
        if (stored.dump().size() > kMaxCredentialBytes) return;
        BilibiliSession loaded;
        if (!DecodeSession(stored, loaded)) return;
        if (loaded.expiresAt > 0 && loaded.expiresAt <= NowUnix()) return;
        std::lock_guard lock(mutex);
        session = std::move(loaded);
        state.status = "signed-in";
        state.userId = session.userId;
        state.qualityCap = kSignedInQualityCap;
        state.detail.clear();
    }

    void StopWorker() {
        {
            std::lock_guard lock(mutex);
            ++generation;
        }
        condition.notify_all();
        if (worker.joinable()) worker.join();
    }

    void Shutdown() {
        if (stopping.exchange(true)) return;
        condition.notify_all();
        if (worker.joinable()) worker.join();
    }

    void StartFlow() {
        StopWorker();
        const auto code = lume::music::mv::GenerateQr({}, options.exchange);
        if (code.url.empty() || code.key.empty()) {
            std::lock_guard lock(mutex);
            state.status = "failed";
            state.qrUrl.clear();
            state.detail = "qr-generate-failed";
            Notify();
            return;
        }
        std::uint64_t ticket = 0;
        {
            std::lock_guard lock(mutex);
            ++generation;
            ticket = generation;
            state.status = "waiting";
            state.qrUrl = code.url;
            state.detail.clear();
        }
        Notify();
        worker = std::thread([this, code, ticket] { Worker(code, ticket); });
    }
};

BilibiliAccountSession::BilibiliAccountSession(BilibiliAccountOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

BilibiliAccountSession::~BilibiliAccountSession() = default;

void BilibiliAccountSession::Start() { impl_->LoadStored(); }

void BilibiliAccountSession::Begin() { impl_->StartFlow(); }

void BilibiliAccountSession::Cancel() {
    impl_->StopWorker();
    std::lock_guard lock(impl_->mutex);
    if (impl_->state.status == "signed-in") return;
    impl_->state.status = "signed-out";
    impl_->state.qrUrl.clear();
    impl_->state.detail.clear();
    impl_->Notify();
}

void BilibiliAccountSession::SignOut() {
    impl_->StopWorker();
    {
        std::lock_guard lock(impl_->mutex);
        impl_->session = BilibiliSession{};
        impl_->state = BilibiliAccountState{};
    }
    try {
        music::auth::ClearCredentials(impl_->options.credentialRoot, std::string_view(kCredentialLabel));
    } catch (...) {
        // The in-memory session is already gone; a leftover file is harmless.
    }
    impl_->Notify();
}

BilibiliAccountState BilibiliAccountSession::State() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state;
}

std::string BilibiliAccountSession::CookieHeader() const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->session.Empty()) return {};
    return impl_->session.CookieHeader();
}

bool BilibiliAccountSession::Drain() {
    // The worker updates the state directly and wakes the shell; there is nothing
    // queued to collect. Drain exists so the shell's pump has one shape for every
    // session.
    return false;
}

void BilibiliAccountSession::Shutdown() {
    if (impl_) impl_->Shutdown();
}

}  // namespace lume::shell
