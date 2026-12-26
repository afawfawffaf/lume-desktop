// Background MV controller. See the header for the threading contract.

#include "apps/shell/music_mv_session.h"

#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/music_providers/bilibili_mv.h"
#include "vendor/nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <unordered_map>

namespace lume::shell {
namespace mv = lume::music::mv;
namespace {

constexpr std::size_t kMaxMediaBytes = 512ull * 1024 * 1024;
// An MV can start its own intro far from the song (uploaded clips often carry a
// 10-20s presenter segment), so the correction reaches well past a few seconds.
constexpr double kMaxOffsetSeconds = 60.0;
constexpr std::size_t kMaxPinsBytes = 256 * 1024;

struct ManualPin {
    std::string bvid;
    std::string query;
};

std::int64_t SteadyMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

struct MusicMvSession::Impl {
    explicit Impl(MusicMvSessionOptions options)
        : options_(std::move(options)), server(nullptr) {
        mv::ThrottlePolicy policy;
        throttle = std::make_unique<mv::SearchThrottle>(policy,
            options_.clock ? options_.clock : mv::Clock{&SteadyMillis});
        if (!options_.exchange) options_.exchange = mv::SendBilibili;
        // The session owns its media server by default: the page only ever sees a
        // loopback lease, and the shell never has to wire a second server up.
        // Tests inject their own because a real one would bind a port.
        if (options_.createServer) {
            server.reset(options_.createServer());
        } else if (!options_.verification) {
            server = std::make_unique<platform::windows::WallpaperMediaServer>("https://lume.local");
        }
        LoadPins();
        worker = std::thread([this] { Run(); });
    }

    ~Impl() { Shutdown(); }

    void Shutdown() {
        {
            std::lock_guard lock(mutex);
            if (stopping) return;
            stopping = true;
        }
        condition.notify_all();
        if (worker.joinable()) worker.join();
        // Drop the lease, then the server: the worker is gone, so nothing can
        // register a new one behind this teardown.
        if (server && !leaseId.empty()) {
            server->Remove(leaseId);
            leaseId.clear();
        }
        server.reset();
    }

    void LoadPins() {
        if (options_.pinsPath.empty()) return;
        platform::windows::LocalSettingsFileStore files;
        std::string text;
        if (!files.ReadBounded(options_.pinsPath, kMaxPinsBytes, text)) return;
        try {
            const auto json = nlohmann::json::parse(text);
            if (!json.is_object() || json.value("version", 0) != 1 ||
                !json.contains("pins") || !json["pins"].is_object()) return;
            for (const auto& [id, value] : json["pins"].items()) {
                if (id.empty() || id.size() > 128 || !value.is_object()) continue;
                const auto bvid = value.value("bvid", std::string{});
                if (bvid.size() != 12 || bvid.compare(0, 2, "BV") != 0) continue;
                auto query = value.value("query", std::string{});
                if (query.size() > 256) query.clear();
                manualPins[id] = ManualPin{bvid, std::move(query)};
            }
        } catch (...) {
            manualPins.clear();
        }
    }

    void SavePins() const {
        if (options_.pinsPath.empty()) return;
        nlohmann::json pins = nlohmann::json::object();
        for (const auto& [id, pin] : manualPins)
            pins[id] = {{"bvid", pin.bvid}, {"query", pin.query}};
        const auto text = nlohmann::json{{"version", 1}, {"pins", std::move(pins)}}.dump();
        platform::windows::LocalSettingsFileStore files;
        const auto temporary = options_.pinsPath + ".tmp";
        if (files.Write(temporary, text)) files.Rename(temporary, options_.pinsPath);
    }

    // --- worker ---------------------------------------------------------

    void Run() {
        for (;;) {
            Work work;
            {
                std::unique_lock lock(mutex);
                condition.wait(lock, [this] { return stopping || pending.has_value(); });
                if (stopping) return;
                work = std::move(*pending);
                pending.reset();
            }
            auto result = Execute(work);
            {
                std::lock_guard lock(mutex);
                completed = std::move(result);
            }
            if (options_.wake) {
                try { options_.wake(); } catch (...) {}
            }
        }
    }

    struct Work {
        std::uint64_t generation = 0;
        mv::Want want;
        int qualityCap = 0;
        // "track" for the current song, "query" for a manual pin, "list" to only
        // return candidates for the picker. Only a query pin survives track
        // changes, so the kinds must stay distinguishable.
        std::string kind = "track";
        // The raw text behind a query pin, echoed to the page so the UI can show
        // what is locked without re-deriving it.
        std::string query;
        // Set for kind=="select": the bvid the user picked from a previous list.
        std::string bvid;
        // The song this request belongs to, so a successful manual pick can be
        // remembered for the next time the song plays.
        std::string trackId;
    };

    struct Completed {
        std::uint64_t generation = 0;
        bool ok = false;
        std::string url;
        std::string bvid;
        std::string title;
        std::string author;
        int width = 0;
        int height = 0;
        std::string detail;
        // Which request produced this, so Apply() knows whether the result is a
        // manual pin (keep it) or a track companion (replace on the next song).
        std::string kind = "track";
        std::string query;
        std::string trackId;
        // Kept alive so the media server's read callback stays valid.
        std::shared_ptr<mv::CdnReader> reader;
        std::size_t bytes = 0;
        // kind=="list" only: the ranked hits the picker shows.
        std::vector<MusicMvChoice> choices;
    };

    Completed Execute(const Work& work) {
        Completed done;
        done.generation = work.generation;
        done.kind = work.kind;
        done.query = work.query;
        done.trackId = work.trackId;

        mv::MvOptions options;
        options.qualityCap = work.qualityCap;
        options.throttle = throttle.get();
        // The signed-in cookie is read here, once per request, and dies with the
        // work item: it is never stored in the resolved result or a state frame.
        {
            std::lock_guard lock(mutex);
            options.cookie = cookie_;
        }

        // Respect the throttle before going out; the worker may sleep here,
        // which is exactly why this is not the UI thread.
        const auto delay = throttle->DelayBefore(work.want.title);
        if (delay > 0) {
            std::unique_lock lock(mutex);
            // Wake early when cancelled or stopped.
            condition.wait_for(lock, std::chrono::milliseconds(delay),
                [this, &work] { return stopping || generation != work.generation; });
            if (stopping || generation != work.generation) {
                done.detail = "superseded";
                return done;
            }
        }

        // Listing does not resolve a playable stream: it only reports the ranked
        // hits so the user can choose. No CDN reader, no lease.
        if (work.kind == "list") {
            std::vector<mv::Ranked> ranked;
            const auto searched = mv::SearchMv(work.want, options, [this] { return stopping.load(); },
                                               options_.exchange, ranked);
            if (!searched.ok) {
                done.detail = searched.detail.empty() ? "list-no-result" : searched.detail;
                return done;
            }
            constexpr std::size_t kMaxChoices = 3;
            done.choices.reserve(std::min(ranked.size(), kMaxChoices));
            for (std::size_t index = 0; index < ranked.size() && index < kMaxChoices; ++index) {
                const auto& item = ranked[index].candidate;
                MusicMvChoice choice;
                choice.bvid = item.bvid;
                choice.title = item.title;
                choice.author = item.author;
                choice.cover = item.pic;
                choice.plays = item.play;
                choice.duration = mv::ParseDuration(item.duration);
                done.choices.push_back(std::move(choice));
            }
            done.ok = !done.choices.empty();
            if (!done.ok) done.detail = "list-empty";
            return done;
        }

        // A chosen bvid skips search entirely: re-running the matcher could pick
        // a different video than the one the user clicked.
        const auto result = work.kind == "select"
            ? mv::ResolveBvid(work.bvid, options, [this] { return stopping.load(); }, options_.exchange)
            : mv::ResolveMv(work.want, options, [this] { return stopping.load(); }, options_.exchange);
        if (!result.ok) {
            done.detail = result.detail;
            return done;
        }
        if (generation != work.generation) {
            done.detail = "superseded";
            return done;
        }

        // Open the CDN reader here: it validates the signature, and a failure
        // means the signed URL is already dead, which the caller should know.
        std::string error;
        auto reader = options_.openReader ? options_.openReader(result.value.track.url, error)
                                          : mv::CdnReader::Open(result.value.track.url, error);
        if (!reader) {
            done.detail = "cdn-" + error;
            return done;
        }
        done.reader = std::move(reader);
        done.bytes = static_cast<std::size_t>(done.reader->Size());
        done.bvid = result.value.bvid;
        done.title = result.value.title;
        done.author = result.value.author;
        done.width = result.value.track.width;
        done.height = result.value.track.height;
        done.ok = true;
        return done;
    }

    // --- UI thread ------------------------------------------------------

    void Submit(const music::Track& track) {
        Work work;
        work.want.title = track.title;
        work.want.artist = track.artist;
        work.want.durationMs = track.duration * 1000.0;
        work.qualityCap = qualityCap_;
        work.kind = "track";
        SubmitWork(std::move(work));
    }

    // A manual pin: the text is the whole request, so no artist or duration is
    // implied and the matcher scores it as a bare title.
    void SubmitQuery(const std::string& query) {
        Work work;
        work.want.title = query;
        work.want.durationMs = 0;
        work.qualityCap = qualityCap_;
        work.kind = "query";
        work.query = query;
        SubmitWork(std::move(work));
    }

    // Listing candidates must not disturb what is on screen: the user is only
    // browsing, and tearing down the current lease here would blank the MV while
    // they decide. So this shares the worker but keeps the existing picture.
    void SubmitListing(const std::string& query) {
        Work work;
        work.want.title = query;
        work.want.durationMs = 0;
        work.qualityCap = qualityCap_;
        work.kind = "list";
        work.query = query;
        SubmitWork(std::move(work), /*keepPicture=*/true);
    }

    // The user picked one of the listed videos; resolve exactly that bvid.
    void SubmitSelection(const std::string& bvid, const std::string& query,
                         const std::string& trackId) {
        Work work;
        work.want.title = query;
        work.want.durationMs = 0;
        work.qualityCap = qualityCap_;
        work.kind = "select";
        work.query = query;
        work.bvid = bvid;
        work.trackId = trackId;
        // 不在这里置 pickPending：界面发来的 pinCandidate 只在 PinCandidate
        // 里置位（同一把锁内开启并让位）。这里再置一次会让"选片成功"的路径
        // 在 Apply 之前就被挡住，反而拖住后续的换歌判定。
        SubmitWork(std::move(work));
    }

    void SubmitWork(Work work, bool keepPicture = false) {
        {
            std::lock_guard lock(mutex);
            ++generation;
            work.generation = generation;
            pending = std::move(work);
            if (!keepPicture) {
                // Drop the old lease immediately: the page is about to be told to
                // stop using it, and keeping it alive would serve a stale track.
                if (server && !leaseId.empty()) {
                    server->Remove(leaseId);
                    leaseId.clear();
                }
                state.url.clear();
                state.bvid.clear();
            }
            state.status = keepPicture ? "listing" : "searching";
            state.detail.clear();
        }
        condition.notify_one();
    }

    void Apply(const Completed& done) {
        if (done.generation != generation) {
            // 这一份结果已被更新的请求取代。如果它是选片请求，让位标记必须清掉，
            // 否则 Update() 会被永久挡住、画面再也不跟随歌曲。
            if (done.kind == "select") { pickFailed = false; pickPending = false; }
            return;  // a newer track already won
        }
        // A listing replaces the candidate list and nothing else: what is on
        // screen stays, because the user is still deciding.
        if (done.kind == "list") {
            if (done.ok) {
                state.choices = done.choices;
                ++state.choicesRevision;
                state.status = "choosing";
                state.detail.clear();
            } else {
                state.choices.clear();
                ++state.choicesRevision;
                state.status = throttle->Cooling() ? "cooling" : "failed";
                state.detail = done.detail;
            }
            return;
        }
        // Selecting consumed the list: the picker must not stay open behind the
        // resolved video.
        if (done.kind == "select") {
            state.choices.clear();
            ++state.choicesRevision;
            // 选片结果到了，让位结束，恢复正常的换歌判定。
            pickPending = false;
            // 本 fork：搜索选定不等于锁定。用户挑了一个 MV 是想现在看这一个，
            // 不是想把画面钉死在这儿——锁定是菜单里单独的开关。所以这里只记录
            // 选择来源，不动 pinsCurrent；换歌时画面照常跟着换。
            state.pinKind = "query";
            state.pinQuery = done.query;
            ApplyResolved(done);
            if (!done.ok) {
                // 选片失败：保持让位，画面停住而不是退回播自动匹配的那个。
                // 但 lastTrackId 要保留——同一首歌的后续 Update 会因为 id 相同
                // 提前返回，换歌时才会走到下面的自动匹配，正好符合"手选的 MV
                // 只对当前这首歌生效"。
                pickFailed = true;
            } else {
                // 选片成功：这一个是用户选的，接下来换歌回到跟随歌曲。
                pickFailed = false;
                // 本 fork：记住这首歌的手选 MV，下次播放同一首歌时优先使用。
                if (!done.trackId.empty()) {
                    manualPins[done.trackId] = ManualPin{done.bvid, done.query};
                    SavePins();
                }
                state.manualMv = lastTrack && manualPins.find(lastTrack->id) != manualPins.end();
            }
            return;
        }
        // Record what was asked for even when it failed: the UI needs to say
        // "locked, but nothing found" rather than silently losing the request.
        if (done.kind == "query") {
            state.pinKind = "query";
            state.pinQuery = done.query;
        } else if (state.pinKind.empty()) {
            state.pinKind = "track";
        }
        ApplyResolved(done);
    }

    // Shared tail: turn a resolved stream into a lease, or record the failure.
    void ApplyResolved(const Completed& done) {
        if (!done.ok) {
            state.status = throttle->Cooling() ? "cooling" : "failed";
            state.detail = done.detail;
            state.url.clear();
            return;
        }
        if (!server) {
            state.status = "failed";
            state.detail = "no-media-server";
            return;
        }
        // Register the lease; the server's read callback closes over the reader.
        platform::windows::WallpaperMediaSource source;
        source.bytes = done.bytes;
        source.contentType = "video/mp4";
        source.extension = "mp4";
        auto reader = done.reader;
        source.read = [reader](std::uint64_t offset, char* buffer, std::size_t capacity,
                               std::size_t& read) {
            return reader->Read(offset, buffer, capacity, read);
        };
        const auto id = "music-mv-" + std::to_string(done.generation);
        const auto url = server->Register(id, std::move(source));
        if (url.empty()) {
            state.status = "failed";
            state.detail = "media-register";
            return;
        }
        leaseId = id;
        state.url = url;
        state.bvid = done.bvid;
        state.title = done.title;
        state.author = done.author;
        state.width = done.width;
        state.height = done.height;
        state.status = "ready";
        state.detail.clear();
        // Each MV has its own intro length, so the offset the user dialled in for
        // this video is restored when it comes back: a per-song correction only
        // helps if it survives the song ending.
        const auto saved = offsets.find(done.bvid);
        offset = saved == offsets.end() ? 0.0 : saved->second;
        state.offset = offset;
    }

    MusicMvSessionOptions options_;
    std::unique_ptr<mv::SearchThrottle> throttle;
    std::unique_ptr<platform::windows::WallpaperMediaServer> server;

    mutable std::mutex mutex;
    std::condition_variable condition;
    std::thread worker;
    std::atomic<bool> stopping{false};

    std::optional<Work> pending;
    std::optional<Completed> completed;
    std::uint64_t generation = 0;
    // 手动选片后置位，直到那次选择的结果落地。开着 MV 时界面会先发
    // setEnabled 再发 pinCandidate，而 pump 周期的 Update() 会拿当前歌曲
    // 抢先解析一次，把用户刚选的那次请求覆盖掉——窗口里就出现了自动匹配的
    // 那个 MV。这个标记让 Update() 在选择落地前不要插手。
    bool pickFailed = false;
    // 选片已提交、结果还没回来。开着 MV 时界面会连发 setEnabled + pinCandidate，
    // 这期间 Update() 一旦拿当前歌曲解析就会把选片顶掉，所以先让位。
    bool pickPending = false;
    std::string leaseId;
    std::string lastTrackId;
    // The full track, not just its id: releasing a pin re-resolves immediately,
    // and that needs the title and artist the matcher scores against.
    std::optional<music::Track> lastTrack;
    MusicMvState state;
    double offset = 0;
    // Per-video corrections, keyed by bvid. A song's MV has its own intro length,
    // so the value the user dialled in is remembered for that video, not globally.
    std::unordered_map<std::string, double> offsets;
    // 本 fork：按歌曲 id 记住的手选 MV。
    std::unordered_map<std::string, ManualPin> manualPins;
    // Sign-in material for the resolve. Guarded by `mutex`; never serialized.
    std::string cookie_;
    int qualityCap_ = 32;
};

MusicMvSession::MusicMvSession(MusicMvSessionOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

MusicMvSession::~MusicMvSession() = default;

void MusicMvSession::Update(const music::MusicSnapshot& snapshot) {
    // Decide under the lock, then submit outside it: Submit takes the lock itself
    // and would deadlock if called while holding it.
    music::Track track;
    std::string selectedBvid, selectedQuery, selectedTrackId;
    bool submit = false;
    {
        std::lock_guard lock(impl_->mutex);
        // 记住当前歌曲（即使 MV 关着，手选也要能记到这首歌名下）。
        if (snapshot.current.has_value()) {
            impl_->lastTrack = *snapshot.current;
            impl_->state.manualMv = impl_->manualPins.find(snapshot.current->id) != impl_->manualPins.end();
        } else {
            impl_->lastTrack.reset();
            impl_->state.manualMv = false;
        }
        if (!impl_->state.enabled) return;
        // A pinned MV is an independent backdrop: the song is irrelevant to it, so
        // a track change or an empty queue must not disturb what is showing.
        if (impl_->state.pinsCurrent) {
            impl_->state.active = true;
            return;
        }
        // Only a track change is interesting; position ticks are ignored so the
        // controller never re-resolves mid-song.
        if (!snapshot.current.has_value()) {
            if (impl_->state.active) {
                impl_->state.active = false;
                impl_->state.status = "idle";
                impl_->state.url.clear();
            }
            impl_->lastTrackId.clear();
            return;
        }
        const auto& current = *snapshot.current;
        if (current.id == impl_->lastTrackId) {
            impl_->state.active = true;
            return;
        }
        impl_->lastTrackId = current.id;
        impl_->state.active = true;
        // 用户刚手动选了一支 MV，这次选择还在解析：同一首歌的后续 Update 不能
        // 拿自动匹配顶掉它。换歌则意味着那一页翻过去了，直接往下走。
        if (impl_->pickPending) return;
        // 本 fork：手选的 MV 只对当前这首歌生效。换歌时清掉选片留下的状态，
        // 回到自动匹配——否则"选了 A 却一直放着 A"会延续到后面每一首歌。
        impl_->pickFailed = false;
        impl_->state.pinKind.clear();
        impl_->state.pinQuery.clear();
        track = current;
        // 本 fork：这首歌之前手选过 MV 时，再次播放优先用它，而不是重新自动匹配。
        const auto saved = impl_->manualPins.find(current.id);
        if (saved != impl_->manualPins.end()) {
            selectedBvid = saved->second.bvid;
            selectedQuery = saved->second.query.empty() ? current.title : saved->second.query;
            selectedTrackId = current.id;
            impl_->state.pinKind = "query";
            impl_->state.pinQuery = saved->second.query;
        }
        submit = true;
    }
    if (submit) {
        if (!selectedBvid.empty()) impl_->SubmitSelection(selectedBvid, selectedQuery, selectedTrackId);
        else impl_->Submit(track);
    }
}

void MusicMvSession::SetEnabled(bool enabled) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->state.enabled == enabled) return;
        impl_->state.enabled = enabled;
        // 用户亲手开关 MV 就是重新表态：先前那次选片（无论成败）不再挡路，
        // 否则失败一次之后画面会一直停着，只能靠重启恢复。
        impl_->pickFailed = false;
        impl_->pickPending = false;
        // 本 fork：手选的 MV 只对当前这首歌生效。重新开启 MV 时回到自动匹配，
        // 所以这里把选片留下的来源标记清掉——旧代码会在 pinsCurrent 为真时
        // 恢复 pinQuery，等于把用户手选的那支又放回来。
        impl_->state.pinKind.clear();
        impl_->state.pinQuery.clear();
        if (!enabled) {
            // Invalidate both a queued request and one already resolving: a
            // disabled MV must not register a late lease or publish a ready URL.
            ++impl_->generation;
            impl_->pending.reset();
            impl_->state.active = false;
            impl_->state.url.clear();
            impl_->state.status = "idle";
            impl_->state.manualMv = false;
            impl_->lastTrackId.clear();
            // The remembered track goes too: re-enabling must follow whatever is
            // playing then, not resume a song the user has since moved past.
            impl_->lastTrack.reset();
            // Unpinning on disable would silently discard the user's setup; keep
            // the pin so re-enabling restores the same backdrop.
            if (impl_->server && !impl_->leaseId.empty()) {
                impl_->server->Remove(impl_->leaseId);
                impl_->leaseId.clear();
            }
        }
    }
    if (!enabled) impl_->condition.notify_all();  // cancel a throttle-delayed resolve
    // 重新开启后由下一次 Update() 决定：有手选记录就用手选，否则自动匹配。
}

bool MusicMvSession::Enabled() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state.enabled;
}

void MusicMvSession::SetOffset(double seconds) {
    if (!(seconds == seconds)) return;  // NaN
    std::lock_guard lock(impl_->mutex);
    impl_->offset = std::clamp(seconds, -kMaxOffsetSeconds, kMaxOffsetSeconds);
    impl_->state.offset = impl_->offset;
    // Remember it against the video it was tuned for. An empty bvid means nothing
    // is resolved yet, so the value applies to whatever resolves next.
    if (!impl_->state.bvid.empty()) impl_->offsets[impl_->state.bvid] = impl_->offset;
}

double MusicMvSession::Offset() const { return impl_->offset; }

void MusicMvSession::SetMode(const std::string& mode) {
    if (mode != "background" && mode != "window") return;
    std::lock_guard lock(impl_->mutex);
    impl_->state.mode = mode;
}

std::string MusicMvSession::Mode() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state.mode;
}

void MusicMvSession::SetCredentials(std::string cookie, int qualityCap) {
    std::lock_guard lock(impl_->mutex);
    impl_->cookie_ = std::move(cookie);
    // Anonymous is capped at 480P by Bilibili regardless of what is asked for.
    impl_->qualityCap_ = impl_->cookie_.empty() ? 32 : std::clamp(qualityCap, 32, 80);
}

int MusicMvSession::QualityCap() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->qualityCap_;
}

void MusicMvSession::Pin() {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->state.enabled) return;
    impl_->state.pinsCurrent = true;
    if (impl_->state.pinKind.empty()) impl_->state.pinKind = "track";
}

bool MusicMvSession::PinQuery(std::string_view query) {
    // Trim and bound before anything else: this text becomes a network request.
    std::string text(query);
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty() || text.size() > 256) return false;
    {
        std::lock_guard lock(impl_->mutex);
        if (!impl_->state.enabled) return false;
        // A query pin is always locked: the whole point is that it outlives songs.
        impl_->state.pinsCurrent = true;
        impl_->state.pinKind = "query";
        impl_->state.pinQuery = text;
    }
    impl_->SubmitQuery(text);
    return true;
}

bool MusicMvSession::SearchCandidates(std::string_view query) {
    std::string text(query);
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty() || text.size() > 256) return false;
    {
        std::lock_guard lock(impl_->mutex);
        // Browsing is allowed while MV is off: picking a specific video is a
        // normal way to turn MV on. Requiring enabled here made the picker sit
        // on "searching" forever, because the command was dropped silently.
        // Remember the text being browsed. PinCandidate reports it back as the
        // pick's description, and without this the state would claim a query pick
        // with no query -- the menu then had nothing to show for it.
        impl_->state.pinQuery = text;
    }
    impl_->SubmitListing(text);
    return true;
}

bool MusicMvSession::PinCandidate(std::string_view bvid) {
    std::string text(bvid);
    if (text.size() != 12 || text.compare(0, 2, "BV") != 0) return false;
    std::string query;
    std::string trackId;
    {
        std::lock_guard lock(impl_->mutex);
        // Picking a candidate is also allowed while MV is off; the pick itself
        // turns MV on. Only the bvid has to be one we just offered.
        const auto found = std::find_if(impl_->state.choices.begin(), impl_->state.choices.end(),
            [&](const MusicMvChoice& choice) { return choice.bvid == text; });
        if (found == impl_->state.choices.end()) return false;
        query = impl_->state.pinQuery;
        trackId = impl_->lastTrack ? impl_->lastTrack->id : std::string{};
        // 在同一把锁里开启并标记让位。界面在"MV 关闭时手搜并选片"会先发
        // setEnabled 再发 pinCandidate，若 pump 周期的 Update() 挤在这中间拿
        // 当前歌曲解析，用户选的那份会被 generation 作废，画面就变成了自动
        // 匹配的那个。让位标记让 Update() 在这次选片落地前不要插手。
        impl_->state.enabled = true;
        impl_->pickFailed = false;
        impl_->pickPending = true;
    }
    impl_->SubmitSelection(text, query, trackId);
    return true;
}

void MusicMvSession::ClearCandidates() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->state.choices.empty()) return;
    impl_->state.choices.clear();
    ++impl_->state.choicesRevision;
    if (impl_->state.status == "choosing") impl_->state.status = impl_->state.url.empty() ? "idle" : "ready";
}

void MusicMvSession::Unpin() {
    // Dropping the flag alone is not enough: the pinned video is still on screen
    // and Update() only re-resolves on a track change, so the user would have to
    // skip a song before their own music came back. Re-resolving here makes the
    // release visible immediately.
    music::Track follow;
    std::string selectedBvid, selectedQuery;
    bool submit = false;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->state.pinsCurrent = false;
        impl_->state.pinKind.clear();
        impl_->state.pinQuery.clear();
        // Releasing the pin also closes any picker that was left open.
        if (!impl_->state.choices.empty()) {
            impl_->state.choices.clear();
            ++impl_->state.choicesRevision;
        }
        // Without a current track there is nothing to follow: drop the pinned
        // picture and let the next snapshot decide what to show.
        if (impl_->state.enabled) {
            if (impl_->lastTrack.has_value()) {
                follow = *impl_->lastTrack;
                const auto saved = impl_->manualPins.find(follow.id);
                if (saved != impl_->manualPins.end()) {
                    selectedBvid = saved->second.bvid;
                    selectedQuery = saved->second.query.empty() ? follow.title : saved->second.query;
                    impl_->state.pinKind = "query";
                    impl_->state.pinQuery = saved->second.query;
                }
                submit = true;
            } else {
                impl_->state.active = false;
                impl_->state.status = "idle";
                impl_->state.url.clear();
                impl_->state.bvid.clear();
                if (impl_->server && !impl_->leaseId.empty()) {
                    impl_->server->Remove(impl_->leaseId);
                    impl_->leaseId.clear();
                }
            }
        }
    }
    if (submit) {
        if (!selectedBvid.empty()) impl_->SubmitSelection(selectedBvid, selectedQuery, follow.id);
        else impl_->Submit(follow);
    }
}

void MusicMvSession::ClearManual() {
    music::Track follow;
    bool submit = false;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->lastTrack.has_value())
            impl_->manualPins.erase(impl_->lastTrack->id);
        impl_->state.manualMv = false;
        impl_->SavePins();
        if (impl_->state.enabled && !impl_->state.pinsCurrent && impl_->lastTrack.has_value()) {
            follow = *impl_->lastTrack;
            impl_->pickFailed = false;
            impl_->pickPending = false;
            impl_->state.pinKind.clear();
            impl_->state.pinQuery.clear();
            submit = true;
        }
    }
    if (submit) impl_->Submit(follow);
}

bool MusicMvSession::Pinned() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->state.pinsCurrent;
}

MusicMvState MusicMvSession::State() const {
    std::lock_guard lock(impl_->mutex);
    auto copy = impl_->state;
    copy.offset = impl_->offset;
    return copy;
}

bool MusicMvSession::Drain() {
    std::optional<Impl::Completed> done;
    {
        std::lock_guard lock(impl_->mutex);
        if (!impl_->completed) return false;
        done = std::move(impl_->completed);
        impl_->completed.reset();
    }
    impl_->Apply(*done);
    return true;
}

void MusicMvSession::Shutdown() { impl_->Shutdown(); }

}  // namespace lume::shell
