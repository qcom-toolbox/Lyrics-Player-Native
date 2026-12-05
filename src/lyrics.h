// Track metadata helpers, LRC parsing, the LRCLIB lookup and the lyrics
// cache — ported from app.js.
#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

using ordered_json = nlohmann::ordered_json;

struct LyricLine {
    double time = 0; // ms
    std::string text;
};

// The player's state after normalizePearState: the raw song object with the
// fields the app reads filled in, in the same key order JSON.stringify shows.
struct TrackState {
    ordered_json raw = ordered_json::object();

    std::string str(const char* key) const;
    std::optional<double> num(const char* key) const;
    bool flag(const char* key) const;
    std::string title() const { return str("title"); }
    std::string artist() const { return str("artist"); }
    std::string videoId() const { return str("videoId"); }
};

TrackState normalizePearState(const ordered_json& song, const ordered_json& extra = ordered_json::object());

std::string normalizeTrackTitle(const std::string& title);
std::string normalizeArtistName(const std::string& artist);
std::optional<int> getTrackDurationSec(const TrackState& state);
double getPlaybackMs(const TrackState& state);
bool isPlayerPaused(const TrackState& state);
std::string buildCacheKey(const TrackState& state);
std::optional<std::string> extractCoverUrl(const TrackState& state);

std::vector<LyricLine> parseLRCString(const std::string& lrc);

// Blocking LRCLIB lookup (worker thread). Returns the synced LRC text, or
// nullopt when nothing matched. Throws std::runtime_error on network errors.
std::optional<std::string> findSyncedLyrics(const TrackState& state);

namespace lyricsCache {
void load();
std::vector<LyricLine> get(const TrackState& state);
std::string sourceFor(const TrackState& state);
void save(const TrackState& state, const std::vector<LyricLine>& lines, const std::string& source);
} // namespace lyricsCache

std::vector<LyricLine> normalizeLinesForStorage(std::vector<LyricLine> lines);

extern const char* const MANUAL_LRC_SOURCE;
