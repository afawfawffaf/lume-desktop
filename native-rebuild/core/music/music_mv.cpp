// Protocol port of bili-mv-window 2.1.9 (index.cjs).
// The MIT License (MIT) Copyright (c) 2026 junxiang255

#include "core/music/music_mv.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace lume::music::mv {
namespace {

constexpr std::uint32_t Replacement = 0xFFFD;

// Decodes one UTF-8 sequence. Invalid input yields Replacement and consumes one
// byte, so a malformed tail can never loop or read past the end.
std::uint32_t Next(std::string_view text, std::size_t& index) {
    const auto lead = static_cast<unsigned char>(text[index]);
    if (lead < 0x80) { ++index; return lead; }
    int extra = 0;
    std::uint32_t value = 0;
    if ((lead & 0xE0) == 0xC0) { extra = 1; value = lead & 0x1F; }
    else if ((lead & 0xF0) == 0xE0) { extra = 2; value = lead & 0x0F; }
    else if ((lead & 0xF8) == 0xF0) { extra = 3; value = lead & 0x07; }
    else { ++index; return Replacement; }
    // Need `extra` continuation bytes after the lead byte.
    if (index + static_cast<std::size_t>(extra) >= text.size()) { ++index; return Replacement; }
    for (int step = 1; step <= extra; ++step) {
        const auto next = static_cast<unsigned char>(text[index + static_cast<std::size_t>(step)]);
        if ((next & 0xC0) != 0x80) { ++index; return Replacement; }
        value = (value << 6) | (next & 0x3F);
    }
    index += static_cast<std::size_t>(extra) + 1;
    // Reject overlong forms, surrogates and out-of-range values.
    if ((extra == 1 && value < 0x80) || (extra == 2 && value < 0x800) ||
        (extra == 3 && value < 0x10000) || value > 0x10FFFF ||
        (value >= 0xD800 && value <= 0xDFFF)) return Replacement;
    return value;
}

void Append(std::uint32_t code, std::string& out) {
    if (code < 0x80) out += static_cast<char>(code);
    else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// JS toLowerCase() also folds the fullwidth Latin block (U+FF21-FF3A to
// U+FF41-FF5A); "ＢＩＬＩ" lowercases to "ｂｉｌｉ". Cyrillic/Greek are left
// alone on purpose: no title in scope needs them, and folding them wrongly is
// worse than not folding at all.
std::string Lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        const auto start = index;
        const auto code = Next(text, index);
        if (code >= 0xFF21 && code <= 0xFF3A) { Append(code + 0x20, out); continue; }
        if (code < 0x80) { out += LowerAscii(static_cast<char>(code)); continue; }
        out.append(text.substr(start, index - start));
    }
    return out;
}

bool IsAsciiWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// True when byte `at` starts a \b-delimited occurrence of `token`. JS \b uses
// \w = [A-Za-z0-9_]; every non-ASCII byte is therefore a boundary, which is why
// "官方MV" matches \bmv\b.
bool TokenAt(std::string_view lower, std::size_t at, std::string_view token) {
    if (at == std::string_view::npos || at > lower.size()) return false;
    if (token.size() > lower.size() - at) return false;
    if (lower.compare(at, token.size(), token) != 0) return false;
    if (at && IsAsciiWordChar(lower[at - 1])) return false;
    const auto end = at + token.size();
    return end >= lower.size() || !IsAsciiWordChar(lower[end]);
}

// True when any \b-delimited occurrence of `token` exists.
bool HasToken(std::string_view lower, std::string_view token) {
    for (auto at = lower.find(token); at != std::string_view::npos;
         at = lower.find(token, at + 1)) {
        if (TokenAt(lower, at, token)) return true;
    }
    return false;
}

// Finds the first \b-delimited "music\s*video" occurrence at or after `from`.
// Returns npos when there is none; `length` receives the matched byte count.
std::size_t FindMusicVideo(std::string_view lower, std::size_t from, std::size_t& length) {
    for (auto at = lower.find("music", from); at != std::string_view::npos;
         at = lower.find("music", at + 1)) {
        if (at && IsAsciiWordChar(lower[at - 1])) continue;
        auto cursor = at + 5;
        while (cursor < lower.size()) {
            const auto c = lower[cursor];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v') break;
            ++cursor;
        }
        if (cursor + 5 > lower.size() || lower.compare(cursor, 5, "video") != 0) continue;
        const auto end = cursor + 5;
        if (end < lower.size() && IsAsciiWordChar(lower[end])) continue;
        length = end - at;
        return at;
    }
    return std::string_view::npos;
}

// Mirrors the JS bracket strip `[（(\[【{][^）)\]】}]*[）)\]】}]` with /g.
// Any closer ends the group, and an opener with no closer after it is left in
// place (the regex simply fails there and the engine advances), not truncated.
std::string RemoveBracketed(std::string_view text) {
    const auto isOpen = [](std::uint32_t code) {
        return code == '(' || code == '[' || code == '{' ||
            code == 0xFF08 || code == 0x3010 || code == 0xFF5B;
    };
    const auto isClose = [](std::uint32_t code) {
        return code == ')' || code == ']' || code == '}' ||
            code == 0xFF09 || code == 0x3011 || code == 0xFF5D;
    };
    std::string out;
    out.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        const auto start = index;
        const auto code = Next(text, index);
        if (!isOpen(code)) { out.append(text.substr(start, index - start)); continue; }
        // Look ahead for any closer; keep the opener untouched when there is none.
        auto scan = index;
        bool closed = false;
        while (scan < text.size()) {
            if (isClose(Next(text, scan))) { closed = true; break; }
        }
        if (!closed) { out.append(text.substr(start, index - start)); continue; }
        out += ' ';
        index = scan;
    }
    return out;
}

// Mirrors `\b(feat|ft|prod|remix|official|mv|music\s*video|lyrics?|video|hd|4k)\b`
// with /gi, replaced by a space. Longer phrases are masked before the shorter
// tokens so "music video" never degrades into a stray "music".
std::string RemoveNoiseWords(std::string_view text) {
    const auto lower = Lower(text);
    std::string masked(lower.size(), '\0');
    const auto mark = [&](std::size_t at, std::size_t length) {
        for (std::size_t i = 0; i < length; ++i) masked[at + i] = 1;
    };
    std::size_t span = 0;
    for (auto at = FindMusicVideo(lower, 0, span); at != std::string_view::npos;
         at = FindMusicVideo(lower, at + span, span)) mark(at, span);
    static constexpr std::array<std::string_view, 10> Words{
        "feat", "ft", "prod", "remix", "official", "mv", "lyrics", "lyric", "video", "hd"};
    for (const auto& word : Words) {
        for (std::size_t at = lower.find(word); at != std::string_view::npos;
             at = lower.find(word, at + 1)) {
            if (TokenAt(lower, at, word)) mark(at, word.size());
        }
    }    for (std::size_t at = lower.find("4k"); at != std::string_view::npos;
         at = lower.find("4k", at + 1)) {
        if (TokenAt(lower, at, "4k")) mark(at, 2);
    }
    std::string out;
    out.reserve(text.size());
    // Rebuild from the original bytes, not the lowercased copy, so keepCase works.
    for (std::size_t i = 0; i < text.size(); ++i) if (!masked[i]) out += text[i];
    return out;
}

// Approximates \p{L}\p{N}: keeps letters and digits, drops punctuation,
// whitespace, symbols and combining marks. An unrecognized script survives
// rather than silently vanishing from the comparison key.
bool KeepCodePoint(std::uint32_t code) {
    if (code < 0x80) return (code >= '0' && code <= '9') || (code >= 'a' && code <= 'z') ||
        (code >= 'A' && code <= 'Z');
    if (code == Replacement) return false;
    if (code <= 0x00BF) return false;                    // Latin-1 punctuation and symbols
    if (code == 0x00D7 || code == 0x00F7) return false;  // multiplication/division signs
    if (code >= 0x0300 && code <= 0x036F) return false;  // combining marks
    if (code >= 0x2000 && code <= 0x2BFF) return false;  // general punctuation, arrows, math
    if (code >= 0x3000 && code <= 0x303F) return false;  // CJK punctuation
    if (code >= 0xFE00 && code <= 0xFE0F) return false;  // variation selectors
    if (code >= 0xFE30 && code <= 0xFE4F) return false;  // CJK compatibility forms
    if (code >= 0xFF00 && code <= 0xFF0F) return false;  // fullwidth punctuation
    if (code >= 0xFF1A && code <= 0xFF20) return false;
    if (code >= 0xFF3B && code <= 0xFF40) return false;
    if (code >= 0xFF5B && code <= 0xFF65) return false;
    if (code >= 0xFFE0 && code <= 0xFFEF) return false;
    if (code >= 0x1F000 && code <= 0x1FAFF) return false;  // emoji and pictographs
    return true;
}

bool Contains(std::string_view haystack, std::string_view needle) {
    return !needle.empty() && haystack.find(needle) != std::string_view::npos;
}

// The NOISE list is matched as plain substrings, exactly like the original: it
// carries no \b, so "翻唱" inside "翻唱晴天" is a hit.
bool HasNoise(std::string_view lower) {
    static constexpr std::array<std::string_view, 22> Words{
        "翻唱", "翻自", "cover", "伴奏", "karaoke", "纯音乐", "钢琴", "吉他",
        "演奏", "弹奏", "教学", "曲谱", "reaction", "解说", "直播", "录播",
        "合集", "混剪", "remix", "鬼畜", "搞笑", "恶搞"};
    for (const auto& word : Words) if (Contains(lower, word)) return true;
    return false;
}

// GOOD mixes \b-delimited ASCII tokens with plain CJK substrings.
bool HasGood(std::string_view lower) {
    if (HasToken(lower, "mv") || HasToken(lower, "hd")) return true;
    std::size_t span = 0;
    if (FindMusicVideo(lower, 0, span) != std::string_view::npos) return true;
    static constexpr std::array<std::string_view, 6> Words{
        "官方", "official", "1080", "4k", "中字", "字幕"};
    for (const auto& word : Words) if (Contains(lower, word)) return true;
    return Contains(lower, "完整版");
}

// First `count` code points of a normalized key, matching the original's
// `slice(0, Math.min(6, length))` window for every non-astral script.
std::string Head(std::string_view text, std::size_t count) {
    std::size_t index = 0;
    std::size_t taken = 0;
    while (index < text.size() && taken < count) { Next(text, index); ++taken; }
    return std::string(text.substr(0, index));
}

}  // namespace

namespace {

// JS \s: ASCII whitespace, NBSP, and the Unicode space separators, including the
// ideographic space U+3000 that Chinese titles actually contain.
bool IsJsSpace(std::uint32_t code) {
    switch (code) {
    case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20:
    case 0xA0: case 0x1680: case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
        return true;
    default:
        return code >= 0x2000 && code <= 0x200A;
    }
}

// Collapses every \s run to one space and trims both ends, matching
// `.replace(/\s+/g, ' ').trim()`.
std::string CollapseSpace(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool pendingSpace = false;
    std::size_t index = 0;
    while (index < text.size()) {
        const auto start = index;
        const auto code = Next(text, index);
        if (IsJsSpace(code)) { pendingSpace = !out.empty(); continue; }
        if (pendingSpace) { out += ' '; pendingSpace = false; }
        out.append(text.substr(start, index - start));
    }
    return out;
}

bool IsAsciiSpace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// JS Number() over a trimmed string, for the parseDuration fields. Returns
// false where JS yields NaN; Number('') is 0, which the original keeps.
// Number() also accepts 0x.., Infinity and exponential forms, but the search API
// only sends "mm:ss" or a plain count, so only that decimal grammar is modelled.
bool ParseJsNumber(std::string_view field, double& value) {
    while (!field.empty() && IsAsciiSpace(static_cast<unsigned char>(field.front()))) field.remove_prefix(1);
    while (!field.empty() && IsAsciiSpace(static_cast<unsigned char>(field.back()))) field.remove_suffix(1);
    if (field.empty()) { value = 0; return true; }
    std::size_t index = 0;
    bool negative = false;
    if (field[index] == '+' || field[index] == '-') { negative = field[index] == '-'; ++index; }
    const auto digitsStart = index;
    double result = 0;
    while (index < field.size() && field[index] >= '0' && field[index] <= '9') {
        result = result * 10 + (field[index] - '0');
        ++index;
    }
    if (index < field.size() && field[index] == '.') {
        ++index;
        double scale = 0.1;
        while (index < field.size() && field[index] >= '0' && field[index] <= '9') {
            result += (field[index] - '0') * scale;
            scale *= 0.1;
            ++index;
        }
    }
    if (index == digitsStart || index != field.size()) return false;
    value = negative ? -result : result;
    return true;
}

}  // namespace

std::string StripTags(std::string_view text) {
    // Matches the original: tags vanish with no replacement, then whitespace runs
    // collapse to one space and the ends are trimmed.
    std::string out;
    out.reserve(text.size());
    bool inTag = false;
    for (const char c : text) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; continue; }
        if (!inTag) out += c;
    }
    return CollapseSpace(out);
}

std::string Normalize(std::string_view text, bool keepCase) {
    auto working = RemoveBracketed(text);
    working = RemoveNoiseWords(working);
    if (!keepCase) working = Lower(working);
    std::string out;
    out.reserve(working.size());
    std::size_t index = 0;
    while (index < working.size()) {
        const auto code = Next(working, index);
        if (KeepCodePoint(code)) Append(code, out);
    }
    return out;
}
// JS Number() over a trimmed string, for the parseDuration fields. Returns
// false where JS yields NaN (Number('') is 0, which the original keeps).
double ParseDuration(std::string_view text) {
    // Faithful to the original: split on ':', Number() each field, reject NaN,
    // then fold as total * 60 + field. Number() accepts signs and decimals, so
    // "-5" is -5 and "04:21.5" is 261.5.
    double total = 0;
    std::size_t index = 0;
    while (true) {
        const auto colon = text.find(':', index);
        const auto field = text.substr(index, colon == std::string_view::npos ? text.npos : colon - index);
        double value = 0;
        if (!ParseJsNumber(field, value)) return 0;
        total = total * 60 + value;
        if (colon == std::string_view::npos) break;
        index = colon + 1;
    }
    return total;
}

bool ScoreCandidate(const Candidate& item, const Want& want, Score& score) {
    const auto title = StripTags(item.title);
    const auto normalized = Normalize(title);
    if (normalized.empty()) return false;

    const auto name = Normalize(want.title);
    const auto artist = Normalize(want.artist);
    const auto uploader = Normalize(item.author);
    const auto seconds = ParseDuration(item.duration);

    double nameScore = 0, artistScore = 0, otherScore = 0;
    bool nameHit = false;

    if (!name.empty()) {
        if (Contains(normalized, name)) {
            nameScore += 62;
            nameHit = true;
        } else {
            const auto head = Head(name, 6);
            if (!head.empty() && Contains(normalized, head)) nameScore += 16;
            else nameScore -= 26;
        }
    }

    // The artist signal reads the uploader, not the title: piling an artist name
    // into a title is trivial, an official or artist-owned channel is not.
    bool uploaderHit = false, titleArtistHit = false, uploaderExact = false;
    if (want.ignoreCase) {
        uploaderHit = !artist.empty() && !uploader.empty() && Contains(uploader, artist);
        titleArtistHit = !artist.empty() && Contains(normalized, artist);
        uploaderExact = !artist.empty() && uploader == artist;
    } else {
        // Raw, untrimmed comparison, as the original does in this branch.
        uploaderHit = !want.artist.empty() && Contains(item.author, want.artist);
        titleArtistHit = !want.artist.empty() && Contains(Normalize(title, true), want.artist);
        const auto trimmed = [](std::string_view value) {
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
            return Lower(value);
        };
        uploaderExact = !want.artist.empty() && trimmed(item.author) == trimmed(want.artist);
    }

    if (uploaderExact) artistScore += 72;
    else if (uploaderHit) artistScore += 40;
    else if (titleArtistHit) artistScore += 18;

    if (seconds >= 45 && seconds <= 900) otherScore += 12;
    if (seconds > 1800 || (seconds > 0 && seconds < 25)) otherScore -= 30;

    otherScore += std::min(30.0, std::log10(static_cast<double>(item.play) + 1) * 6);

    const auto lowerTitle = Lower(title);
    if (HasGood(lowerTitle)) otherScore += 14;
    if (HasNoise(lowerTitle)) otherScore -= 55;

    if (want.durationMs > 0 && seconds > 0) {
        const auto delta = std::fabs(seconds - want.durationMs / 1000.0);
        if (delta < 10) otherScore += 22;
        else if (delta < 35) otherScore += 9;
        else if (delta > 240) otherScore -= 14;
    }

    score.total = nameScore + artistScore + otherScore;
    score.name = nameScore;
    score.artist = artistScore;
    score.other = otherScore;
    score.nameHit = nameHit;
    score.artistHit = uploaderHit || titleArtistHit;
    score.artistSource = uploaderExact ? ArtistSource::UploaderExact :
        uploaderHit ? ArtistSource::Uploader :
        titleArtistHit ? ArtistSource::Title : ArtistSource::None;
    return true;
}

std::vector<Ranked> RankCandidates(std::vector<Candidate> items, const Want& want) {
    std::vector<Ranked> ranked;
    ranked.reserve(items.size());
    for (auto& item : items) {
        Score score;
        if (ScoreCandidate(item, want, score)) ranked.push_back({std::move(item), score});
    }
    std::stable_sort(ranked.begin(), ranked.end(),
        [](const Ranked& a, const Ranked& b) { return b.score.total < a.score.total; });
    return ranked;
}

bool PickVideoTrack(const std::vector<VideoTrack>& tracks, int qnCap, VideoTrack& out) {
    std::vector<const VideoTrack*> usable;
    usable.reserve(tracks.size());
    for (const auto& track : tracks) if (!track.url.empty()) usable.push_back(&track);
    if (usable.empty()) return false;

    std::vector<const VideoTrack*> underCap;
    for (const auto* track : usable) if (track->id <= qnCap) underCap.push_back(track);
    const auto& pool = underCap.empty() ? usable : underCap;

    // Compatibility ranking: AVC decodes everywhere, AV1 ships with Chromium,
    // HEVC needs a system decoder and otherwise paints black. `0` is "anything
    // else". Within a group the highest id at or below the cap wins.
    static constexpr std::array<int, 4> Preference{7, 13, 12, 0};
    for (const auto wanted : Preference) {
        std::vector<const VideoTrack*> group;
        for (const auto* track : pool) {
            const auto match = wanted != 0 ? track->codecid == wanted :
                track->codecid != 7 && track->codecid != 12 && track->codecid != 13;
            if (match) group.push_back(track);
        }
        if (group.empty()) continue;
        std::stable_sort(group.begin(), group.end(),
            [](const VideoTrack* a, const VideoTrack* b) { return b->id < a->id; });
        out = *group.front();
        return true;
    }
    return false;
}

int QualityToQn(std::string_view quality) {
    if (quality == "4k") return 120;
    if (quality == "1080p60") return 116;
    if (quality == "1080p") return 80;
    if (quality == "720p") return 64;
    if (quality == "480p") return 32;
    return 0;
}

}  // namespace lume::music::mv
