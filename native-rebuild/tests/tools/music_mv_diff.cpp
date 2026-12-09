// Differential harness: replays the shared case file through
// core/music/music_mv.cpp and compares every field against the output the
// original bili-mv-window index.cjs produced.
//
// Usage: lume-music-mv-diff <cases.json> <expected.json>
// Exits non-zero and prints the first N mismatches on any divergence.

#include "core/music/music_mv.h"
#include "vendor/nlohmann/json.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using nlohmann::json;
using namespace lume::music::mv;

std::string ReadFile(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        std::cerr << "cannot open " << path << '\n';
        std::exit(2);
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

int failures = 0;
constexpr int kMaxReported = 25;

std::string Esc(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

void Fail(const std::string& label, const std::string& got, const std::string& want) {
    ++failures;
    if (failures <= kMaxReported)
        std::cerr << "MISMATCH " << label << "\n  got:  " << got << "\n  want: " << want << '\n';
}

// Compares the double the way the JS output prints it. Exact equality is too
// strict: the two sides can differ in the last bit of a log10 result, so values
// are compared with a relative tolerance and printed at 15 significant digits.
bool SameNum(double got, const json& want) {
    if (want.is_null() || !want.is_number()) return false;
    const auto target = want.get<double>();
    if (!std::isfinite(got) || !std::isfinite(target)) return got == target;
    if (got == target) return true;
    const auto scale = std::max(std::fabs(got), std::fabs(target));
    return scale > 0 && std::fabs(got - target) <= scale * 1e-12;
}

std::string Num(double value) {
    if (!std::isfinite(value)) return "nonfinite";
    std::ostringstream out;
    out.precision(15);
    out << value;
    return out.str();
}

std::string NumFromJson(const json& value) {
    if (value.is_null()) return "null";
    return Num(value.get<double>());
}

const char* ArtistName(ArtistSource source) {
    switch (source) {
    case ArtistSource::UploaderExact: return "uploader-exact";
    case ArtistSource::Uploader: return "uploader";
    case ArtistSource::Title: return "title";
    case ArtistSource::None: return "";
    }
    return "";
}

std::string WantKey(const json& want) {
    const auto title = want.value("title", std::string{});
    const auto artist = want.value("artist", std::string{});
    const auto duration = want.contains("durationMs") ? want["durationMs"].get<double>() : 0.0;
    const auto ignoreCase = !want.contains("ignoreCase") || want["ignoreCase"].get<bool>();
    return title + "|" + artist + "|" + Num(duration) + "|" + (ignoreCase ? "true" : "false");
}

Candidate ToCandidate(const json& item) {
    Candidate candidate;
    candidate.bvid = item.value("bvid", std::string{});
    candidate.title = item.value("title", std::string{});
    candidate.author = item.value("author", std::string{});
    candidate.duration = item.value("duration", std::string{});
    candidate.play = item.value("play", 0ull);
    return candidate;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: " << argv[0] << " <cases.json> <expected.json>\n";
        return 2;
    }
    const auto cases = json::parse(ReadFile(argv[1]));
    const auto expected = json::parse(ReadFile(argv[2]));
    if (!cases.is_object() || !expected.is_array()) {
        std::cerr << "unexpected input shape\n";
        return 2;
    }

    const auto& titles = cases.at("titles");
    const auto& durations = cases.at("durations");
    const auto& wants = cases.at("wants");
    const auto& candidates = cases.at("candidates");
    const auto& trackSets = cases.at("trackSets");

    // Index the reference records by their identifying fields.
    std::vector<const json*> strip, norm, dur, score, rank, pick;
    for (const auto& record : expected) {
        const auto kind = record.value("kind", std::string{});
        if (kind == "strip") strip.push_back(&record);
        else if (kind == "norm") norm.push_back(&record);
        else if (kind == "dur") dur.push_back(&record);
        else if (kind == "score") score.push_back(&record);
        else if (kind == "rank") rank.push_back(&record);
        else if (kind == "pick") pick.push_back(&record);
    }

    // stripTags
    for (std::size_t i = 0; i < titles.size() && i < strip.size(); ++i) {
        const auto got = StripTags(titles[i].get<std::string>());
        const auto want = strip[i]->at("out").get<std::string>();
        if (got != want) Fail("strip[" + std::to_string(i) + "] in=" + Esc(titles[i].get<std::string>()), Esc(got), Esc(want));
    }

    // normalize, both case modes, in the order the reference emitted them.
    for (std::size_t i = 0; i < norm.size(); ++i) {
        const auto input = norm[i]->at("in").get<std::string>();
        const auto keepCase = norm[i]->at("keepCase").get<bool>();
        const auto got = Normalize(input, keepCase);
        const auto want = norm[i]->at("out").get<std::string>();
        if (got != want)
            Fail(std::string("norm keepCase=") + (keepCase ? "1" : "0") + " in=" + Esc(input), Esc(got), Esc(want));
    }

    // parseDuration
    for (std::size_t i = 0; i < durations.size() && i < dur.size(); ++i) {
        const auto input = durations[i].get<std::string>();
        const auto got = ParseDuration(input);
        const auto& want = dur[i]->at("out");
        if (!SameNum(got, want)) Fail("dur in=" + Esc(input), Num(got), NumFromJson(want));
    }

    // scoreCandidate
    for (std::size_t w = 0; w < wants.size(); ++w) {
        Want want;
        want.title = wants[w].value("title", std::string{});
        want.artist = wants[w].value("artist", std::string{});
        want.durationMs = wants[w].contains("durationMs") ? wants[w]["durationMs"].get<double>() : 0.0;
        want.ignoreCase = !wants[w].contains("ignoreCase") || wants[w]["ignoreCase"].get<bool>();
        const auto key = WantKey(wants[w]);
        for (std::size_t c = 0; c < candidates.size(); ++c) {
            const auto item = ToCandidate(candidates[c]);
            Score s;
            const auto ok = ScoreCandidate(item, want, s);
            // The reference records appear in want-major, candidate-minor order.
            const auto index = w * candidates.size() + c;
            if (index >= score.size()) break;
            const auto& record = *score[index];
            if (record.at("want").get<std::string>() != key) {
                Fail("score ordering", record.at("want").get<std::string>(), key);
                continue;
            }
            if (!ok) {
                if (!record.at("out").is_null()) Fail("score null want=" + key + " bvid=" + item.bvid, "null", "value");
                continue;
            }
            if (record.at("out").is_null()) {
                Fail("score value want=" + key + " bvid=" + item.bvid, "value", "null");
                continue;
            }
            const auto& out = record.at("out");
            const auto label = "score want=" + key + " bvid=" + item.bvid;
            if (!SameNum(s.total, out.at("total"))) Fail(label + " total", Num(s.total), NumFromJson(out.at("total")));
            if (!SameNum(s.name, out.at("name"))) Fail(label + " name", Num(s.name), NumFromJson(out.at("name")));
            if (!SameNum(s.artist, out.at("artist"))) Fail(label + " artist", Num(s.artist), NumFromJson(out.at("artist")));
            if (!SameNum(s.other, out.at("other"))) Fail(label + " other", Num(s.other), NumFromJson(out.at("other")));
            if (s.nameHit != out.at("nameHit").get<bool>()) Fail(label + " nameHit", s.nameHit ? "1" : "0", out.at("nameHit").get<bool>() ? "1" : "0");
            if (s.artistHit != out.at("artistHit").get<bool>()) Fail(label + " artistHit", s.artistHit ? "1" : "0", out.at("artistHit").get<bool>() ? "1" : "0");
            const auto source = out.at("artistSource").is_null() ? std::string{} : out.at("artistSource").get<std::string>();
            if (std::string(ArtistName(s.artistSource)) != source)
                Fail(label + " artistSource", ArtistName(s.artistSource), source.empty() ? "null" : source);
        }
    }

    // rankCandidates
    for (std::size_t w = 0; w < wants.size() && w < rank.size(); ++w) {
        Want want;
        want.title = wants[w].value("title", std::string{});
        want.artist = wants[w].value("artist", std::string{});
        want.durationMs = wants[w].contains("durationMs") ? wants[w]["durationMs"].get<double>() : 0.0;
        want.ignoreCase = !wants[w].contains("ignoreCase") || wants[w]["ignoreCase"].get<bool>();
        std::vector<Candidate> items;
        items.reserve(candidates.size());
        for (const auto& entry : candidates) items.push_back(ToCandidate(entry));
        const auto ranked = RankCandidates(std::move(items), want);
        std::string got;
        for (const auto& entry : ranked) { if (!got.empty()) got += ","; got += entry.candidate.bvid; }
        std::string expectedOrder;
        for (const auto& bvid : rank[w]->at("order")) { if (!expectedOrder.empty()) expectedOrder += ","; expectedOrder += bvid.get<std::string>(); }
        if (got != expectedOrder) Fail("rank want=" + WantKey(wants[w]), got, expectedOrder);
    }

    // pickVideoTrack
    for (std::size_t i = 0; i < trackSets.size() && i < pick.size(); ++i) {
        const auto& set = trackSets[i];
        std::vector<VideoTrack> tracks;
        for (const auto& entry : set.at("tracks")) {
            VideoTrack track;
            track.url = entry.contains("baseUrl") ? entry.value("baseUrl", std::string{}) : entry.value("url", std::string{});
            track.id = entry.value("id", 0);
            track.codecid = entry.value("codecid", 0);
            tracks.push_back(track);
        }
        VideoTrack picked;
        const auto ok = PickVideoTrack(tracks, set.at("cap").get<int>(), picked);
        const auto& record = *pick[i];
        const auto name = set.value("name", std::string{});
        if (record.at("set").get<std::string>() != name) {
            Fail("pick ordering", record.at("set").get<std::string>(), name);
            continue;
        }
        if (!ok) {
            if (!record.at("out").is_null()) Fail("pick null set=" + name, "null", "value");
            continue;
        }
        if (record.at("out").is_null()) {
            Fail("pick value set=" + name, "value", "null");
            continue;
        }
        const auto& out = record.at("out");
        if (picked.url != out.at("url").get<std::string>())
            Fail("pick url set=" + name, picked.url, out.at("url").get<std::string>());
        if (picked.id != out.at("id").get<int>())
            Fail("pick id set=" + name, std::to_string(picked.id), std::to_string(out.at("id").get<int>()));
        if (picked.codecid != out.at("codecid").get<int>())
            Fail("pick codecid set=" + name, std::to_string(picked.codecid), std::to_string(out.at("codecid").get<int>()));
    }

    if (failures) {
        std::cerr << "\n" << failures << " mismatch(es)\n";
        return 1;
    }
    std::cout << "music mv differential passed: "
              << (strip.size() + norm.size() + dur.size() + score.size() + rank.size() + pick.size())
              << " reference records\n";
    return 0;
}
