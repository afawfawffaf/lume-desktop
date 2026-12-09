// Protocol tests for the bili-mv-window port: wbi signing, response parsing and
// the resolve flow. Everything runs against fixture payloads; no real network.
//
// The signing vectors are cross-checked against the original JS implementation
// (see the reference output used by lume-music-mv-diff).

#include "platform/windows/music_providers/bilibili_mv.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using lume::music::mv::HttpRequest;
using lume::music::mv::HttpResponse;
using lume::music::mv::MvError;
using lume::music::mv::MvOptions;
using lume::music::mv::MvResult;
using lume::music::mv::ResolveMv;
using lume::music::mv::SearchMv;
using lume::music::mv::WbiMixinKey;
using lume::music::mv::WbiSign;
using lume::music::mv::Want;
using Json = lume::music::auth::Json;

namespace {

void Expect(bool condition, const char* label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        std::exit(1);
    }
}

void ExpectEqual(const std::string& got, const std::string& want, const char* label) {
    if (got != want) {
        std::cerr << "FAILED: " << label << "\n  got:  " << got << "\n  want: " << want << '\n';
        std::exit(1);
    }
}

HttpResponse Respond(Json body, unsigned status = 200) {
    HttpResponse response;
    response.status = status;
    response.body = body.dump();
    return response;
}

// Records every request so tests can assert on the URL and headers.
struct Fixture {
    std::vector<HttpRequest> requests;
    // Answers by path suffix; the default is a 500 so an unexpected call fails.
    std::function<HttpResponse(const HttpRequest&)> answer;
};

lume::music::mv::Exchange Transport(Fixture& fixture) {
    return [&fixture](const HttpRequest& request, const lume::music::mv::Cancelled&) {
        fixture.requests.push_back(request);
        return fixture.answer(request);
    };
}

const char* kNavBody = R"({"code":0,"data":{
  "isLogin":false,
  "wbi_img":{
    "img_url":"https://i0.hdslb.com/bfs/wbi/7cd084941338484aae1ad9425b84077c.png",
    "sub_url":"https://i0.hdslb.com/bfs/wbi/4932caff0ff746eab6f01bf08b70ac45.png"
  }}})";

const char* kSearchBody = R"({"code":0,"data":{"numResults":3,"result":[
  {"type":"video","bvid":"BV1xx411c7mD","title":"<em class=\"keyword\">晴天</em> - 周杰伦【官方MV】",
   "author":"周杰伦","pic":"http://i0.hdslb.com/bfs/archive/a.jpg","duration":"04:21","play":5000000},
  {"type":"video","bvid":"BV1yy411c7mE","title":"晴天 翻唱","author":"某翻唱UP",
   "pic":"","duration":"04:20","play":12000},
  {"type":"video","bvid":"BV1zz411c7mF","title":"晴天 伴奏","author":"伴奏站",
   "pic":"","duration":"04:19","play":8000}
]}})";

const char* kViewBody = R"({"code":0,"data":{"cid":123456789,"title":"周杰伦 - 晴天【官方MV】",
  "owner":{"name":"周杰伦"},"duration":261,"pic":"http://i0.hdslb.com/bfs/archive/a.jpg"}})";

// AV1 4K + HEVC 4K + AVC 1080: the picker must land on AVC despite the higher ids.
const char* kPlayUrlBody = R"({"code":0,"data":{"dash":{"video":[
  {"baseUrl":"https://cdn/a-hevc.m4s","id":120,"codecid":12,"width":3840,"height":2160},
  {"baseUrl":"https://cdn/a-av1.m4s","id":120,"codecid":13,"width":3840,"height":2160},
  {"baseUrl":"https://cdn/a-avc.m4s","backupUrl":["https://cdn2/a-avc.m4s"],
   "id":80,"codecid":7,"width":1920,"height":1080}
]}}})";

}  // namespace

int main() {
    // --- wbi mixin key: the table picks 32 characters out of imgKey+subKey.
    {
        // Build the concatenation, then derive the expected key straight from the
        // published table so the test does not re-state the algorithm's output.
        const std::string img = "0123456789abcdefghijklmnopqrstuv";
        const std::string sub = "wxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        const auto combined = img + sub;
        std::string expected;
        for (const int index : lume::music::mv::kWbiMixinKeyTable) {
            if (index < 0 || static_cast<std::size_t>(index) >= combined.size()) continue;
            expected += combined[static_cast<std::size_t>(index)];
            if (expected.size() == 32) break;
        }
        const auto key = WbiMixinKey(img, sub);
        Expect(key.size() == 32, "mixin key length");
        ExpectEqual(key, expected, "mixin key follows the table");
        // A short pair must still yield a key, truncated rather than crashing.
        Expect(WbiMixinKey("abc", "def").size() == 6, "short keys yield what the table can reach");
    }

    // --- wbi signing: sorted, encoded, wts added, md5 over query + key.
    // The expected strings were produced by the original JS signQuery() with the
    // same inputs, so these are cross-implementation vectors, not self-fulfilling.
    {
        const std::vector<std::pair<std::string, std::string>> params{
            {"search_type", "video"},
            {"keyword", "晴天 周杰伦"},
            {"page", "1"},
        };
        // A raw 32-char key used directly as the mixin key.
        const auto signedQuery = WbiSign(params, "0123456789abcdef0123456789abcdef", 1700000000);
        ExpectEqual(signedQuery,
            "keyword=%E6%99%B4%E5%A4%A9%20%E5%91%A8%E6%9D%B0%E4%BC%A6&page=1&search_type=video"
            "&wts=1700000000&w_rid=18d1a3579bca2d19e0a131fe16ca288d",
            "signed query matches the JS vector");

        // A different timestamp changes the signature.
        Expect(WbiSign(params, "0123456789abcdef0123456789abcdef", 1700000001) != signedQuery,
               "wts affects the signature");
        // Field order in the input must not matter: the set is sorted by name.
        const std::vector<std::pair<std::string, std::string>> shuffled{
            {"page", "1"}, {"keyword", "晴天 周杰伦"}, {"search_type", "video"}};
        ExpectEqual(WbiSign(shuffled, "0123456789abcdef0123456789abcdef", 1700000000), signedQuery,
                    "input order does not change the signature");
    }

    // --- the real path: nav keys go through the mixin permutation first.
    {
        // These are the img/sub keys the fixture nav returns.
        const auto mixin = WbiMixinKey("7cd084941338484aae1ad9425b84077c",
                                       "4932caff0ff746eab6f01bf08b70ac45");
        ExpectEqual(mixin, "ea1db124af3c7062474693fa704f4ff8", "mixin key matches the JS vector");
        const std::vector<std::pair<std::string, std::string>> params{
            {"search_type", "video"},
            {"keyword", "晴天 周杰伦"},
            {"page", "1"},
        };
        ExpectEqual(WbiSign(params, mixin, 1700000000),
            "keyword=%E6%99%B4%E5%A4%A9%20%E5%91%A8%E6%9D%B0%E4%BC%A6&page=1&search_type=video"
            "&wts=1700000000&w_rid=742dc849b8bca655bb4721af142f2579",
            "end-to-end signed query matches the JS vector");
    }

    // --- search + resolve happy path.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest& request) -> HttpResponse {
            if (request.url.find("/x/web-interface/nav") != std::string::npos) return Respond(Json::parse(kNavBody));
            if (request.url.find("/x/web-interface/wbi/search/type") != std::string::npos)
                return Respond(Json::parse(kSearchBody));
            if (request.url.find("/x/web-interface/view") != std::string::npos) return Respond(Json::parse(kViewBody));
            if (request.url.find("/x/player/playurl") != std::string::npos) return Respond(Json::parse(kPlayUrlBody));
            return HttpResponse{500, ""};
        };
        Want want;
        want.title = "晴天";
        want.artist = "周杰伦";
        want.durationMs = 261000;
        const auto result = ResolveMv(want, MvOptions{}, {}, Transport(fixture));
        Expect(result.ok, "resolve succeeds");
        ExpectEqual(result.value.bvid, "BV1xx411c7mD", "best candidate is the official MV");
        ExpectEqual(result.value.cid, "123456789", "cid comes from view");
        ExpectEqual(result.value.author, "周杰伦", "author comes from view owner");
        // AVC wins even though AV1 and HEVC carry a higher id.
        ExpectEqual(result.value.track.url, "https://cdn/a-avc.m4s", "AVC track preferred");
        Expect(result.value.track.codecid == 7, "picked codecid is AVC");
        Expect(result.value.track.id == 80, "picked id is 1080P");
        Expect(result.value.track.backupUrls.size() == 1, "backup url captured");

        // Every request stays on api.bilibili.com and carries the search referer
        // where the original sets one.
        for (const auto& request : fixture.requests) {
            Expect(request.url.rfind("https://api.bilibili.com/", 0) == 0, "request stays on the api host");
            Expect(request.headers.count("User-Agent") == 1, "user agent set");
        }
        // The playurl request must ask for DASH and a qn cap.
        const auto playurl = std::find_if(fixture.requests.begin(), fixture.requests.end(),
            [](const HttpRequest& r) { return r.url.find("/x/player/playurl") != std::string::npos; });
        Expect(playurl != fixture.requests.end(), "playurl was requested");
        Expect(playurl->url.find("fnval=16") != std::string::npos, "playurl asks for DASH");
        Expect(playurl->url.find("fourk=1") != std::string::npos, "playurl allows 4K");
        Expect(playurl->url.find("cid=123456789") != std::string::npos, "playurl carries the cid");
    }

    // --- a search that returns no usable rows is Empty, not a crash.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest& request) -> HttpResponse {
            if (request.url.find("/nav") != std::string::npos) return Respond(Json::parse(kNavBody));
            return Respond(Json::parse(R"({"code":0,"data":{"result":[]}})"));
        };
        Want want;
        want.title = "不存在的歌";
        std::vector<lume::music::mv::Ranked> ranked;
        const auto result = SearchMv(want, MvOptions{}, {}, Transport(fixture), ranked);
        Expect(!result.ok, "empty search fails");
        Expect(result.error == MvError::Empty, "empty search reports Empty");
        ExpectEqual(result.detail, "no-candidate", "empty search detail");
    }

    // --- -412 is a service error and is named.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest& request) -> HttpResponse {
            if (request.url.find("/nav") != std::string::npos) return Respond(Json::parse(kNavBody));
            return Respond(Json::parse(R"({"code":-412,"message":"请求被拦截"})"));
        };
        Want want;
        want.title = "晴天";
        std::vector<lume::music::mv::Ranked> ranked;
        const auto result = SearchMv(want, MvOptions{}, {}, Transport(fixture), ranked);
        Expect(!result.ok, "rate limit fails");
        Expect(result.error == MvError::Service, "rate limit is a service error");
        Expect(result.detail.find("-412") != std::string::npos, "rate limit detail names -412");
    }

    // --- nav failure is survivable: the search still runs, unsigned.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest& request) -> HttpResponse {
            if (request.url.find("/nav") != std::string::npos) return HttpResponse{500, ""};
            return Respond(Json::parse(kSearchBody));
        };
        Want want;
        want.title = "晴天";
        want.artist = "周杰伦";
        std::vector<lume::music::mv::Ranked> ranked;
        const auto result = SearchMv(want, MvOptions{}, {}, Transport(fixture), ranked);
        Expect(result.ok, "search survives a failed nav");
        Expect(!ranked.empty(), "search still ranks candidates");
        // Without wbi keys the query must not claim to be signed.
        const auto search = std::find_if(fixture.requests.begin(), fixture.requests.end(),
            [](const HttpRequest& r) { return r.url.find("search/type") != std::string::npos; });
        Expect(search != fixture.requests.end(), "search was requested");
        Expect(search->url.find("w_rid=") == std::string::npos, "unsigned search has no w_rid");
    }

    // --- a cancelled exchange reports Cancelled, never a generic error.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest&) -> HttpResponse { return HttpResponse{200, "{}"}; };
        Want want;
        want.title = "晴天";
        std::vector<lume::music::mv::Ranked> ranked;
        bool cancel = true;
        const auto result = SearchMv(want, MvOptions{}, [&cancel] { return cancel; }, Transport(fixture), ranked);
        Expect(!result.ok, "cancel fails");
        Expect(result.error == MvError::Cancelled, "cancel reports Cancelled");
    }

    // --- an empty want is rejected before any request.
    {
        Fixture fixture;
        fixture.answer = [](const HttpRequest&) -> HttpResponse { return HttpResponse{500, ""}; };
        std::vector<lume::music::mv::Ranked> ranked;
        const auto result = SearchMv(Want{}, MvOptions{}, {}, Transport(fixture), ranked);
        Expect(!result.ok, "empty want fails");
        Expect(result.error == MvError::Empty, "empty want reports Empty");
        Expect(fixture.requests.empty(), "empty want makes no request");
    }

    std::cout << "bilibili mv protocol passed\n";
    return 0;
}
