#include "lyrics.h"

#include "net.h"
#include "settings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <regex>
#include <stdexcept>

const char* const MANUAL_LRC_SOURCE = "manual lrc";

static const char* LRCLIB_UA = "PearLyrics/1.0.0 (https://github.com/pear-lyrics-overlay)";
static const char* LYRICS_CACHE_STORAGE_KEY = "pear-lyrics-cache-v1";
static const size_t LYRICS_CACHE_MAX_ENTRIES = 80;

// ------------------------------------------------------------ TrackState

static const ordered_json* field(const ordered_json& j, const char* key) {
    if (!j.is_object()) return nullptr;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return nullptr;
    return &*it;
}

std::string TrackState::str(const char* key) const {
    auto* v = field(raw, key);
    if (!v) return "";
    if (v->is_string()) return v->get<std::string>();
    if (v->is_number()) return v->dump();
    return "";
}

static std::optional<double> toNumber(const ordered_json& v) {
    if (v.is_number()) return v.get<double>();
    if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        // JS Number(): trimmed, empty = 0, otherwise the whole string must parse.
        auto b = s.find_first_not_of(" \t\n\r");
        if (b == std::string::npos) return 0.0;
        auto e = s.find_last_not_of(" \t\n\r");
        std::string t = s.substr(b, e - b + 1);
        char* end = nullptr;
        double d = std::strtod(t.c_str(), &end);
        if (end && *end == 0) return d;
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<double> TrackState::num(const char* key) const {
    auto* v = field(raw, key);
    if (!v) return std::nullopt;
    return toNumber(*v);
}

bool TrackState::flag(const char* key) const {
    auto* v = field(raw, key);
    return v && v->is_boolean() && v->get<bool>();
}

// JS `a || b`: first truthy.
static bool truthy(const ordered_json* v) {
    if (!v) return false;
    if (v->is_boolean()) return v->get<bool>();
    if (v->is_string()) return !v->get_ref<const std::string&>().empty();
    if (v->is_number()) {
        double d = v->get<double>();
        return d != 0 && !std::isnan(d);
    }
    return true;
}

TrackState normalizePearState(const ordered_json& song, const ordered_json& extra) {
    TrackState st;
    ordered_json s = song.is_object() ? song : ordered_json::object();
    ordered_json out = s;
    auto setOr = [&](const char* key, const ordered_json* a, const ordered_json* b) {
        // `a || b`, or `a ?? b` callers pass b only when a is nullish.
        if (truthy(a)) out[key] = *a;
        else if (b) out[key] = *b;
        else out.erase(key);
    };
    auto setNullish = [&](const char* key, std::initializer_list<const ordered_json*> chain) {
        for (auto* v : chain) {
            if (v) {
                out[key] = *v;
                return;
            }
        }
        out.erase(key);
    };
    const ordered_json* exPlaying = field(extra, "isPlaying");
    bool paused = (exPlaying && exPlaying->is_boolean() && !exPlaying->get<bool>()) ||
                  (field(s, "isPaused") && s["isPaused"].is_boolean() && s["isPaused"].get<bool>()) ||
                  (field(extra, "paused") && extra["paused"].is_boolean() && extra["paused"].get<bool>());

    setOr("title", field(s, "title"), field(extra, "title"));
    setOr("artist", field(s, "artist"), field(extra, "artist"));
    setOr("videoId", field(s, "videoId"), field(extra, "videoId"));
    setNullish("songDuration", {field(s, "songDuration"), field(s, "duration"), field(extra, "songDuration")});
    if (field(extra, "position")) out["elapsedSeconds"] = extra["position"];
    else setNullish("elapsedSeconds", {field(s, "elapsedSeconds"), field(extra, "elapsedSeconds")});
    out["isPaused"] = paused;
    setNullish("imageSrc", {field(s, "imageSrc"), field(s, "image"), field(extra, "imageSrc")});
    setNullish("album", {field(s, "album"), field(extra, "album")});
    st.raw = std::move(out);
    return st;
}

// ------------------------------------------------------------ metadata

std::string normalizeTrackTitle(const std::string& title) {
    if (title.empty()) return "";
    static const std::regex tags(R"(\s*[\(\[][^\)\]]*(official|video|audio|lyric|visualizer|hd|4k|topic)[^\)\]]*[\)\]]\s*)",
                                 std::regex::icase);
    static const std::regex topic(R"(\s*-\s*topic\s*$)", std::regex::icase);
    static const std::regex spaces(R"(\s+)");
    std::string t = std::regex_replace(title, tags, " ");
    t = std::regex_replace(t, topic, "");
    t = std::regex_replace(t, spaces, " ");
    auto b = t.find_first_not_of(' ');
    auto e = t.find_last_not_of(' ');
    return b == std::string::npos ? "" : t.substr(b, e - b + 1);
}

static std::string trim(const std::string& s) {
    auto b = s.find_first_not_of(" \t\n\r");
    if (b == std::string::npos) return "";
    auto e = s.find_last_not_of(" \t\n\r");
    return s.substr(b, e - b + 1);
}

std::string normalizeArtistName(const std::string& artist) {
    if (artist.empty()) return "";
    static const std::regex topic(R"(\s*-\s*topic\s*$)", std::regex::icase);
    static const std::regex seps(R"(\s*(,|&|\band\b|\bet\b)\s*)", std::regex::icase);
    std::string a = std::regex_replace(artist, topic, "");
    a = std::regex_replace(a, seps, ", ");
    return trim(a);
}

std::optional<int> getTrackDurationSec(const TrackState& state) {
    for (const char* key : {"songDuration", "duration", "lengthSeconds", "length", "totalDuration"}) {
        auto v = state.num(key);
        if (v && !std::isnan(*v) && *v > 0) {
            double n = *v;
            return static_cast<int>(n > 10000 ? std::round(n / 1000) : std::round(n));
        }
    }
    return std::nullopt;
}

double getPlaybackMs(const TrackState& state) {
    auto e = state.num("elapsedSeconds");
    if (e && !std::isnan(*e)) return *e * 1000;
    if (auto t = state.num("elapsedTime")) return *t;
    if (auto p = state.num("progress")) return *p;
    return 0;
}

bool isPlayerPaused(const TrackState& state) { return state.flag("isPaused") || state.flag("paused"); }

static std::string jsNumber(double d) {
    if (d == std::floor(d) && std::fabs(d) < 1e15) return std::to_string(static_cast<long long>(d));
    char buf[32];
    snprintf(buf, sizeof buf, "%.15g", d);
    return buf;
}

std::string buildCacheKey(const TrackState& state) {
    if (!state.videoId().empty()) return "vid:" + state.videoId();
    auto d = getTrackDurationSec(state);
    return "meta:" + normalizeTrackTitle(state.title()) + "|" + normalizeArtistName(state.artist()) + "|" +
           jsNumber(d ? *d : 0);
}

std::optional<std::string> extractCoverUrl(const TrackState& state) {
    for (const char* key : {"imageSrc", "cover", "coverArt", "albumCover", "thumbnail", "artwork"}) {
        auto* v = field(state.raw, key);
        if (v && v->is_string()) {
            std::string t = trim(v->get<std::string>());
            if (!t.empty()) return t;
        }
    }
    if (!state.videoId().empty()) return "https://i.ytimg.com/vi/" + state.videoId() + "/maxresdefault.jpg";
    return std::nullopt;
}

// ------------------------------------------------------------ LRC

std::vector<LyricLine> parseLRCString(const std::string& lrc) {
    std::vector<LyricLine> out;
    static const std::regex timeRe(R"(\[(\d+):(\d{2})(?:\.(\d{1,3}))?\])");
    size_t start = 0;
    while (start <= lrc.size()) {
        size_t nl = lrc.find('\n', start);
        std::string line = lrc.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::vector<double> stamps;
        for (std::sregex_iterator it(line.begin(), line.end(), timeRe), end; it != end; ++it) {
            int minutes = std::stoi((*it)[1]);
            int seconds = std::stoi((*it)[2]);
            std::string frac = (*it)[3].matched ? (*it)[3].str() : "000";
            while (frac.size() < 3) frac += '0';
            stamps.push_back((minutes * 60 + seconds) * 1000.0 + std::stoi(frac.substr(0, 3)));
        }
        std::string textOnly = trim(std::regex_replace(line, timeRe, ""));
        if (!textOnly.empty()) for (double t : stamps) out.push_back({t, textOnly});
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.time < b.time; });
    return out;
}

std::vector<LyricLine> normalizeLinesForStorage(std::vector<LyricLine> lines) {
    std::vector<LyricLine> out;
    for (auto& l : lines) {
        l.text = trim(l.text);
        if (!l.text.empty()) out.push_back(std::move(l));
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.time < b.time; });
    return out;
}

// ------------------------------------------------------------ LRCLIB

static std::optional<nlohmann::json> lrclibFetch(const std::string& path,
                                                 const std::vector<std::pair<std::string, std::string>>& params) {
    std::string url = "https://lrclib.net/api/" + path;
    char sep = '?';
    for (auto& [k, v] : params) {
        if (v.empty()) continue;
        url += sep + k + "=" + urlEncode(v);
        sep = '&';
    }
    HttpResponse r = httpGet(url, {{"User-Agent", LRCLIB_UA}});
    if (r.status == 404) return std::nullopt;
    if (r.status == 0) throw std::runtime_error(r.error.empty() ? "Failed to fetch" : r.error);
    if (r.status < 200 || r.status >= 300) throw std::runtime_error("LRCLIB HTTP " + std::to_string(r.status));
    return nlohmann::json::parse(r.body);
}

static bool hasSynced(const nlohmann::json& t) {
    return t.is_object() && t.contains("syncedLyrics") && t["syncedLyrics"].is_string() &&
           !t["syncedLyrics"].get_ref<const std::string&>().empty();
}

static const nlohmann::json* pickSyncedMatch(const std::optional<nlohmann::json>& results,
                                             std::optional<int> durationSec, bool strict) {
    std::vector<const nlohmann::json*> withSync;
    if (results && results->is_array())
        for (auto& t : *results) if (hasSynced(t)) withSync.push_back(&t);
    if (!durationSec) return withSync.empty() ? nullptr : withSync[0];
    auto distance = [&](const nlohmann::json* t) {
        auto it = t->find("duration");
        if (it == t->end() || !it->is_number() || it->get<double>() == 0) return std::numeric_limits<double>::infinity();
        return std::fabs(it->get<double>() - *durationSec);
    };
    std::stable_sort(withSync.begin(), withSync.end(), [&](auto a, auto b) { return distance(a) < distance(b); });
    const nlohmann::json* best = withSync.empty() ? nullptr : withSync[0];
    return !strict || (best && distance(best) <= 5) ? best : nullptr;
}

std::optional<std::string> findSyncedLyrics(const TrackState& state) {
    std::string title = normalizeTrackTitle(state.title());
    std::string artist = normalizeArtistName(state.artist());
    std::string firstArtist = artist.substr(0, artist.find(", "));
    std::string album = state.str("album");
    if (album.empty()) album = state.str("albumName");
    auto durationSec = getTrackDurationSec(state);

    if (durationSec) {
        auto track = lrclibFetch("get", {{"track_name", title}, {"artist_name", artist}, {"album_name", album},
                                         {"duration", std::to_string(*durationSec)}});
        if (track && hasSynced(*track)) return (*track)["syncedLyrics"].get<std::string>();
    }

    std::vector<std::vector<std::pair<std::string, std::string>>> searches;
    searches.push_back({{"track_name", title}, {"artist_name", artist}});
    if (firstArtist != artist) searches.push_back({{"track_name", title}, {"artist_name", firstArtist}});
    searches.push_back({{"q", title + " " + firstArtist}});
    std::optional<nlohmann::json> artistResults;
    for (auto& params : searches) {
        auto results = lrclibFetch("search", params);
        if (!artistResults && results) artistResults = results; // `??=`
        if (auto* m = pickSyncedMatch(results, durationSec, true)) return (*m)["syncedLyrics"].get<std::string>();
    }
    if (auto* m = pickSyncedMatch(artistResults, durationSec, false)) return (*m)["syncedLyrics"].get<std::string>();
    return std::nullopt;
}

// ------------------------------------------------------------ cache

namespace {
struct CacheEntry {
    std::vector<LyricLine> lines;
    std::string source, title, artist;
    double savedAt = 0;
};
// Insertion-ordered like a JS Map.
std::vector<std::pair<std::string, CacheEntry>> g_cache;

CacheEntry* find(const std::string& key) {
    for (auto& [k, e] : g_cache) if (k == key) return &e;
    return nullptr;
}

void persist() {
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    for (auto& [k, e] : g_cache) {
        nlohmann::ordered_json lines = nlohmann::ordered_json::array();
        for (auto& l : e.lines) lines.push_back({{"time", l.time}, {"text", l.text}});
        j[k] = {{"lines", lines}, {"source", e.source}, {"title", e.title}, {"artist", e.artist}, {"savedAt", e.savedAt}};
    }
    storage::set(LYRICS_CACHE_STORAGE_KEY, j.dump());
}
} // namespace

namespace lyricsCache {

void load() {
    g_cache.clear();
    auto raw = storage::get(LYRICS_CACHE_STORAGE_KEY);
    if (!raw) return;
    try {
        auto j = nlohmann::ordered_json::parse(*raw);
        for (auto& [k, v] : j.items()) {
            CacheEntry e;
            if (v.contains("lines") && v["lines"].is_array())
                for (auto& l : v["lines"]) e.lines.push_back({l.value("time", 0.0), l.value("text", std::string())});
            e.source = v.value("source", std::string());
            e.title = v.value("title", std::string());
            e.artist = v.value("artist", std::string());
            e.savedAt = v.value("savedAt", 0.0);
            g_cache.emplace_back(k, std::move(e));
        }
    } catch (...) {
        g_cache.clear();
    }
}

std::vector<LyricLine> get(const TrackState& state) {
    auto* e = find(buildCacheKey(state));
    return e ? e->lines : std::vector<LyricLine>{};
}

std::string sourceFor(const TrackState& state) {
    auto* e = find(buildCacheKey(state));
    return e ? e->source : "";
}

void save(const TrackState& state, const std::vector<LyricLine>& lines, const std::string& source) {
    std::string key = buildCacheKey(state);
    // A manually loaded .lrc always wins over an online result for the same key.
    if (auto* e = find(key); e && e->source == MANUAL_LRC_SOURCE && source != MANUAL_LRC_SOURCE) return;
    auto normalized = normalizeLinesForStorage(lines);
    if (normalized.empty()) return;
    double now = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    CacheEntry entry{normalized, source, state.title(), state.artist(), now};
    if (auto* e = find(key)) *e = std::move(entry);
    else g_cache.emplace_back(key, std::move(entry));

    if (g_cache.size() > LYRICS_CACHE_MAX_ENTRIES) {
        auto oldest = std::min_element(g_cache.begin(), g_cache.end(),
                                       [](auto& a, auto& b) { return a.second.savedAt < b.second.savedAt; });
        g_cache.erase(oldest);
    }
    persist();
}

} // namespace lyricsCache
