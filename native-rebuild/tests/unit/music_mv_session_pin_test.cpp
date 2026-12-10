// Behaviour tests for the independent-background pin.
//
// The pin is what makes the MV a standalone backdrop: while it is set, a track
// change or an empty queue must not disturb what is showing. These tests drive a
// real session with an injected transport, so they cover the actual state machine
// rather than a mock of it.

#include "apps/shell/music_mv_session.h"
#include "platform/windows/music_providers/bilibili_mv.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

using lume::shell::MusicMvSession;
using lume::shell::MusicMvSessionOptions;
using lume::music::MusicSnapshot;
using lume::music::PlaybackStatus;
using lume::music::Track;
using lume::music::mv::HttpRequest;
using lume::music::mv::HttpResponse;

void Expect(bool condition, const char* label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        std::exit(1);
    }
}

// A transport that answers the resolve flow with fixture payloads and counts
// how many searches were actually issued.
struct Fixture {
    int searches = 0;
    std::string lastKeyword;
};

HttpResponse Respond(const std::string& body) {
    HttpResponse response;
    response.status = 200;
    response.body = body;
    return response;
}

// Two different videos, so a track change is observable in the state.
std::string SearchBody(const std::string& bvid, const std::string& title) {
    return R"({"code":0,"data":{"numResults":1,"result":[{"type":"video","bvid":")" + bvid +
        R"(","title":")" + title + R"(","author":"姝屾墜","pic":"","duration":"04:21","play":1000000}]}})";
}

std::string ViewBody(const std::string& cid) {
    return R"({"code":0,"data":{"cid":)" + cid +
        R"(,"title":"娴嬭瘯 MV","owner":{"name":"姝屾墜"},"duration":261,"pic":""}})";
}

std::string PlayUrlBody() {
    return R"({"code":0,"data":{"dash":{"video":[{"baseUrl":"https://cdn.example/a.m4s",)"
           R"("id":80,"codecid":7,"width":1920,"height":1080}]}}})";
}

lume::music::mv::Exchange Transport(Fixture& fixture, bool fail = false) {
    return [&fixture, fail](const HttpRequest& request, const lume::music::mv::Cancelled&) {
        if (request.url.find("/x/web-interface/nav") != std::string::npos)
            return Respond(R"({"code":0,"data":{"wbi_img":{"img_url":"https://i0/x/7cd084941338484aae1ad9425b84077c.png",)"
                           R"("sub_url":"https://i0/x/4932caff0ff746eab6f01bf08b70ac45.png"}}})");
        if (request.url.find("search/type") != std::string::npos) {
            ++fixture.searches;
            const auto at = request.url.find("keyword=");
            if (at != std::string::npos) fixture.lastKeyword = request.url.substr(at, 60);
            if (fail) return HttpResponse{500, ""};
            // Vary the video with the keyword so a track change is visible.
            if (request.url.find("Second") != std::string::npos)
                return Respond(SearchBody("BV1second000", "Second Song"));
            return Respond(SearchBody("BV1first0000", "First Song"));
        }
        if (request.url.find("/x/web-interface/view") != std::string::npos)
            return Respond(ViewBody("111111"));
        if (request.url.find("/x/player/playurl") != std::string::npos) return Respond(PlayUrlBody());
        // The CDN probe is a real network call the session makes through
        // CdnReader, which has no injection point. Fail the test loudly rather
        // than silently succeeding if it ever reaches this branch.
        return HttpResponse{404, ""};
    };
}

// These tests are about the pin state machine, not about the CDN. The reader is
// replaced with one that always fails, which is exactly what the session does
// when a signed URL has expired: report the failure and keep the intent. That
// keeps the tests offline without pretending a video was resolved.
std::shared_ptr<lume::music::mv::CdnReader> NoReader(const std::string&, std::string& error) {
    error = "test-no-cdn";
    return {};
}

// A real media server would bind a loopback port. The session tolerates a null
// one: it reports "no-media-server" instead of registering a lease, which is
// another state these tests assert against the pin.
lume::platform::windows::WallpaperMediaServer* NoServer() { return nullptr; }

MusicSnapshot SnapshotWith(const std::string& id, const std::string& title) {
    MusicSnapshot snapshot;
    snapshot.status = PlaybackStatus::Playing;
    snapshot.playing = true;
    Track track;
    track.id = id;
    track.title = title;
    track.artist = "姝屾墜";
    track.duration = 261;
    snapshot.current = track;
    return snapshot;
}

MusicSnapshot EmptySnapshot() {
    MusicSnapshot snapshot;
    snapshot.status = PlaybackStatus::Empty;
    return snapshot;
}

// Drains until the session leaves "searching", or gives up. The resolution runs
// on the session's own worker, so the test polls the same way the shell does.
bool Settle(MusicMvSession& session, int timeoutMs = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        session.Drain();
        const auto state = session.State();
        if (state.status != "searching") return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

// Waits for one specific status. Settle() alone is not enough for the picker: a
// listing leaves "searching" for "choosing", but the state may still read "ready"
// from the previous resolve on the frame the work is submitted, and a plain
// "not searching" check would return before the worker ever picked it up.
bool SettleTo(MusicMvSession& session, const std::string& wanted, int timeoutMs = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        session.Drain();
        const auto state = session.State();
        if (state.status == wanted) return true;
        if (state.status != "searching" && state.status != "listing" && state.status != "choosing" &&
            state.status != "ready") return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

}  // namespace

int main() {
    // --- pinning survives a track change: the whole point of the feature.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        // A manual query pin does not need a song at all.
        Expect(session.PinQuery("Background Video"), "pinQuery accepted");
        Expect(session.Pinned(), "pinQuery pins");
        Expect(Settle(session), "pinQuery settles");

        const auto pinned = session.State();
        // The CDN probe fails in this fixture (no network), so the pin can only
        // reach "failed"; what matters here is that the request was issued and
        // the pin state is recorded.
        Expect(pinned.pinsCurrent, "state reports the pin");
        Expect(pinned.pinKind == "query", "pin kind is recorded as a query");
        Expect(pinned.pinQuery == "Background Video", "pin query text is echoed back");
        Expect(fixture.searches >= 1, "a pinned query performs a search");

        const auto searchesBefore = fixture.searches;
        // A track change must not trigger another search while pinned.
        session.Update(SnapshotWith("track-a", "First Song"));
        session.Update(SnapshotWith("track-b", "Second Song"));
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        session.Drain();
        Expect(fixture.searches == searchesBefore, "a pinned MV ignores track changes");

        // An empty queue must not clear the pin either.
        session.Update(EmptySnapshot());
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        session.Drain();
        const auto afterEmpty = session.State();
        Expect(afterEmpty.pinsCurrent, "an empty queue keeps the pin");

        session.Shutdown();
    }

    // --- unpinning returns to following the song.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "track MV settles");
        session.Pin();
        Expect(session.Pinned(), "pin takes effect");

        session.Unpin();
        Expect(!session.Pinned(), "unpin clears the pin");
        const auto state = session.State();
        Expect(state.pinKind.empty() && state.pinQuery.empty(), "unpin clears the pin description");

        // After unpinning, a new track is followed again.
        const auto searchesBefore = fixture.searches;
        session.Update(SnapshotWith("track-b", "Second Song"));
        Expect(Settle(session), "track change settles after unpin");
        Expect(fixture.searches > searchesBefore, "an unpinned MV follows the new track");

        session.Shutdown();
    }

    // --- pinQuery rejects unusable text instead of issuing a request.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        Expect(!session.PinQuery("   "), "blank query rejected");
        Expect(!session.PinQuery(""), "empty query rejected");
        Expect(!session.PinQuery(std::string(300, 'a')), "oversized query rejected");
        Expect(fixture.searches == 0, "rejected queries issue no search");

        // A disabled session accepts no pin: nothing would be shown anyway.
        session.SetEnabled(false);
        Expect(!session.PinQuery("Anything"), "a disabled session rejects pins");

        session.Shutdown();
    }

    // --- a failed resolve reports failure but keeps the pin intent, so the UI
    // can tell "locked but nothing found" from "not locked".
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture, /*fail=*/true);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);
        Expect(session.PinQuery("Will Not Resolve"), "pinQuery accepted with a failing transport");
        Expect(Settle(session), "failing resolve settles");
        const auto state = session.State();
        Expect(state.status == "failed", "a failed resolve reports failure");
        Expect(state.pinsCurrent, "the pin is kept after a failure");
        session.Shutdown();
    }

    // --- releasing a pin restores the current song immediately, without waiting
    // for the user to skip a track.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "track MV settles before the pin");
        session.Pin();
        Expect(session.Pinned(), "pin takes effect");

        // The pin makes the song irrelevant, so the session keeps running while
        // the user moves on. That move is what a release must pick up.
        session.Update(SnapshotWith("track-b", "Second Song"));
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        session.Drain();
        const auto searchesWhilePinned = fixture.searches;

        session.Unpin();
        Expect(!session.Pinned(), "unpin clears the pin");
        Expect(Settle(session), "unpin re-resolves without a track change");
        Expect(fixture.searches > searchesWhilePinned,
               "unpin searches for the current song right away");

        session.Shutdown();
    }

    // --- releasing a pin with nothing playing clears the pinned picture instead
    // of leaving a video that belongs to no song.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "track MV settles before the pin");
        session.Pin();

        // The queue empties while pinned: the pin survives, as designed.
        session.Update(EmptySnapshot());
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        session.Drain();
        Expect(session.Pinned(), "an empty queue keeps the pin");

        session.Unpin();
        const auto state = session.State();
        Expect(!state.pinsCurrent, "unpin clears the pin with an empty queue");
        Expect(!state.active, "unpinning with nothing playing stops the MV");
        Expect(state.status == "idle", "unpinning with nothing playing goes idle");

        session.Shutdown();
    }

    // --- choosing a search hit is not a pin.
    //
    // The picker exists so the user can say "show this video now". That is a
    // one-off choice, not a decision to freeze the picture forever: locking is a
    // separate switch in the menu. Selecting used to set the pin, so every pick
    // silently turned the MV into an independent backdrop and the next song kept
    // showing the old video.
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "track MV settles before the picker");
        Expect(!session.Pinned(), "following the song is not a pin");

        Expect(session.SearchCandidates("鏅村ぉ"), "a listing is accepted");
        Expect(SettleTo(session, "choosing"), "the listing settles");
        const auto listed = session.State();
        Expect(!listed.choices.empty(), "the listing offers candidates");
        Expect(!listed.pinsCurrent, "listing does not pin");

        const auto bvid = listed.choices.front().bvid;
        Expect(session.PinCandidate(bvid), "a listed candidate is accepted");
        Expect(Settle(session), "the chosen video settles");

        const auto chosen = session.State();
        Expect(!chosen.pinsCurrent, "choosing a hit does not pin the picture");
        Expect(chosen.pinKind == "query", "the choice is recorded as a query pick");

        // 这个 fixture 的 openReader 永远失败，所以上面的选择是一次失败的选片。
        // 失败之后画面必须停住：不能再拿这首歌自动匹配的结果顶上——用户手选了
        // A 却看到自动挑的 B，比什么都不放更让人困惑。要恢复跟随，用户得重新
        // 选片，或者自己把 MV 关掉再打开。
        Expect(chosen.status == "failed", "a pick with no readable stream reports failure");
        // 本 fork：手选的 MV 只对当前这首歌生效，所以换歌之后应当回到自动匹配。
        const auto searchesBefore = fixture.searches;
        session.Update(SnapshotWith("track-b", "Second Song"));
        Expect(Settle(session), "the next track settles after a failed pick");
        Expect(fixture.searches > searchesBefore,
            "the next song goes back to the automatic match once the manual pick is over");

        session.Shutdown();
    }

    // --- 手动搜索并选片必须压过"当前歌曲自动匹配的那个"。
    // 这是用户实际撞到的问题：MV 关着的时候去搜索、挑了一条，结果画面上
    // 放的是自动匹配的那支。原因是界面先发 setEnabled 再发 pinCandidate，
    // 而 pump 周期的 Update() 挤在中间拿当前歌曲解析了一次，把选片作废。
    // 现在 PinCandidate 自己在同一把锁里开启并标记让位，中间插不进自动解析。
    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);

        // 注意：这里不先 SetEnabled，就是"MV 关闭"的状态。
        Expect(!session.Enabled(), "the card starts with MV off");

        // 一首歌正在放，但 MV 关着——这正是用户去手动搜索时的场景。
        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(!session.Enabled(), "a track playing with MV off does not switch it on");

        // 关闭状态下也要能列候选。
        Expect(session.SearchCandidates("Search Me"), "a listing is accepted while MV is off");
        Expect(SettleTo(session, "choosing"), "the listing settles without turning MV on");
        const auto listed = session.State();
        Expect(!session.Enabled(), "listing candidates does not switch MV on by itself");
        Expect(!listed.choices.empty(), "the listing offers candidates");

        const auto bvid = listed.choices.front().bvid;
        const auto searchesBefore = fixture.searches;
        Expect(session.PinCandidate(bvid), "a pick is accepted while MV is off");
        // 选片本身应当开启 MV。
        Expect(session.Enabled(), "picking a candidate turns MV on");
        // 同一首歌的后续 Update 不能拿自动匹配顶掉这次选择。
        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "the pick settles");
        Expect(fixture.searches == searchesBefore,
            "the pick itself does not trigger an automatic song search");

        // 手选的 MV 只对当前这首歌生效：换歌之后回到自动匹配。
        const auto searchesAfterPick = fixture.searches;
        session.Update(SnapshotWith("track-b", "Second Song"));
        Expect(Settle(session), "the next track settles after a manual pick");
        Expect(fixture.searches > searchesAfterPick,
            "the manual pick applies to that one song only, not the ones after it");

        session.Shutdown();
    }


    {
        Fixture fixture;
        MusicMvSessionOptions options;
        options.wake = [] {};
        options.exchange = Transport(fixture);
        options.openReader = NoReader;
        options.createServer = NoServer;
        MusicMvSession session(options);
        session.SetEnabled(true);

        session.Update(SnapshotWith("track-a", "First Song"));
        Expect(Settle(session), "track MV settles before pinning a pick");
        Expect(session.SearchCandidates("鏅村ぉ"), "a listing is accepted");
        Expect(SettleTo(session, "choosing"), "the listing settles");
        const auto listed = session.State();
        Expect(!listed.choices.empty(), "the listing offers candidates");
        Expect(session.PinCandidate(listed.choices.front().bvid), "a candidate is accepted");
        Expect(Settle(session), "the chosen video settles");

        // The user now asks for it to stay: the pick's description survives.
        session.Pin();
        const auto pinned = session.State();
        Expect(pinned.pinsCurrent, "an explicit lock takes effect");
        Expect(pinned.pinKind == "query", "the lock keeps the picked query kind");
        Expect(!pinned.pinQuery.empty(), "the lock keeps the picked query text");

        // And now a track change must not disturb it.
        const auto searchesBefore = fixture.searches;
        session.Update(SnapshotWith("track-b", "Second Song"));
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        session.Drain();
        Expect(fixture.searches == searchesBefore, "a locked pick ignores track changes");

        session.Shutdown();
    }

    std::cout << "mv session pin behaviour passed\n";
    return 0;
}

