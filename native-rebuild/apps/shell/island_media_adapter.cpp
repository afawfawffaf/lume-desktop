#include "apps/shell/island_media_adapter.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/text_util.h"
#include <algorithm>
#include <chrono>
#include <utility>

namespace lume::shell {
IslandMediaAdapter::IslandMediaAdapter(ResolveArtwork artwork, ReadLyrics lyrics, ConvertLyrics convert)
    : resolveArtwork_(std::move(artwork)), readLyrics_(std::move(lyrics)), convertLyrics_(std::move(convert)) {}

dynamic_island::Media IslandMediaAdapter::Project(const music::MusicSnapshot& snapshot, bool lyricsEnabled) {
    dynamic_island::Media media;
    if (!snapshot.current) return media;

    media.session = snapshot.session; media.id = snapshot.current->id;
    media.artwork = resolveArtwork_(*snapshot.current);
    media.title = text::Wide(snapshot.current->title); media.artist = text::Wide(snapshot.current->artist);
    media.available = snapshot.status != music::PlaybackStatus::Error;
    media.playing = snapshot.playing; media.position = snapshot.position;
    media.duration = snapshot.current->duration;
    media.energy = static_cast<float>(snapshot.analysis.energy);
    if (lyricsEnabled) {
        const auto lines = readLyrics_();
        // Preserve the existing track/count/first-text identity and cache
        // lifetime; projection does not introduce another lyric fetch policy.
        const auto key = snapshot.current->id + "#" + std::to_string(lines.size()) + "#" +
            (lines.empty() ? std::string{} : lines.front().fullText);
        if (key != lyricsKey_) { lyricsKey_ = key; lyrics_ = convertLyrics_(lines); }
        media.lyrics = lyrics_;
    }
    // Auto-gain: the analysis bins scale with Lume's output volume (the host
    // analyzes its playback buffer), so at low volume the bars collapsed to
    // their resting stubs. Track a rolling mean bar level and scale the bars
    // toward it; the mean decays in silence, and the scale is clamped so
    // silence stays silence.
    float sum = 0;
    for (const auto bin : snapshot.analysis.bins) sum += static_cast<float>(bin);
    const float mean = sum / static_cast<float>(music::kMusicAnalysisBins);
    rollingMean_ = rollingMean_ > 0 ? rollingMean_ * 0.9f + mean * 0.1f : mean;
    const float scale = rollingMean_ > 0.01f ? std::clamp(0.35f / rollingMean_, 0.5f, 8.0f) : 1.0f;
    // Interpolate the 32 analysis bins onto the 40 island bars: each bar
    // samples the bin-space position it covers, keeping every range group
    // (bass, mids, vocals, highs) visible across the wider row.
    constexpr auto barCount = decltype(media.spectrum){}.size();
    for (std::size_t i = 0; i < barCount; ++i) {
        const double position = static_cast<double>(i) * (music::kMusicAnalysisBins - 1) / (barCount - 1);
        const auto low = static_cast<std::size_t>(std::floor(position));
        const auto high = std::min(low + 1, music::kMusicAnalysisBins - 1);
        const float fraction = static_cast<float>(position - low);
        const float lowValue = static_cast<float>(snapshot.analysis.bins[low]);
        const float highValue = static_cast<float>(snapshot.analysis.bins[high]);
        const float interpolated = lowValue * (1 - fraction) + highValue * fraction;
        const float peak = std::max(interpolated, std::max(lowValue, highValue) * 0.6f);
        media.spectrum[i] = std::clamp(peak * scale, 0.0f, 1.0f);
    }
    return media;
}
}
