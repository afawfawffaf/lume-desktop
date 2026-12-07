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
    // their resting stubs — with vocals, whose sustained spectrum the
    // smoothing flattens further, the bars looked completely frozen. Track a
    // rolling peak and scale the bars toward it, the way the standalone
    // spectrum widget's auto sensitivity works. Silence stays silence: the
    // rolling peak decays when every bin is zero.
    // Normalize by the rolling MEAN bar level, not the peak: peak
    // normalization lets one dominant bass bin flatten every other bar into
    // invisibility. The mean keeps relative proportions while the scale
    // adapts to output volume and track loudness. The mean decays in
    // silence, and the scale is clamped so silence stays silence.
    float sum = 0;
    for (const auto bin : snapshot.analysis.bins) sum += static_cast<float>(bin);
    const float mean = sum / static_cast<float>(music::kMusicAnalysisBins);
    rollingMean_ = rollingMean_ > 0 ? rollingMean_ * 0.9f + mean * 0.1f : mean;
    const float scale = rollingMean_ > 0.01f ? std::clamp(0.35f / rollingMean_, 0.5f, 8.0f) : 1.0f;
    for (std::size_t i = 0; i < media.spectrum.size(); ++i) {
        const auto begin = i * music::kMusicAnalysisBins / media.spectrum.size();
        const auto end = std::max(begin + 1, (i + 1) * music::kMusicAnalysisBins / media.spectrum.size());
        float bar = 0;
        for (auto n = begin; n < end; ++n) bar = std::max(bar, static_cast<float>(snapshot.analysis.bins[n]));
        media.spectrum[i] = std::clamp(bar * scale, 0.0f, 1.0f);
    }
    {
        static std::chrono::steady_clock::time_point last;
        const auto now = std::chrono::steady_clock::now();
        if (now - last > std::chrono::seconds(1)) {
            last = now;
            std::string bars;
            for (const auto v : media.spectrum) bars += " " + std::to_string(v).substr(0, 4);
            platform::windows::diag::Log("island-spectrum", "bars:" + bars);
        }
    }
    return media;
}
}
