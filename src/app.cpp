#include "app.h"

#include "core.h"
#include "jsutil.h"
#include "platform.h"
#include "settings.h"
#include "text.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace {

constexpr double API_POLL_MS = 150;
constexpr double API_POLL_WS_MS = 2000;
constexpr double PEAR_WS_RECONNECT_MS = 3000;
constexpr double DEFAULT_LYRICS_LEAD_SEC = 1;
constexpr double DEFAULT_NOTE_DELAY_SEC = 1.5;
constexpr double LYRICS_RETRY_MS = 10000;
constexpr double LAST_LINE_FALLBACK_MS = 4000;
constexpr double INSTRUMENTAL_GAP_MS = 6000;
constexpr double MIN_LINE_MS = 500;
constexpr double MAX_WORD_SLOT_MS = 1500;
constexpr float KB_LINE_HEIGHT = 0.92f;

const char* TIMING_OFFSET_STORAGE_KEY = "pear-lyrics-timing-lead";
const char* HOST_STORAGE_KEY = "pear-api-host";
const char* MAX_LINE_STORAGE_KEY = "pear-lyrics-max-line";
const char* NOTE_DELAY_STORAGE_KEY = "pear-lyrics-note-delay";
const char* HOLD_LINE_STORAGE_KEY = "pear-lyrics-hold-line";
const char* END_EARLY_STORAGE_KEY = "pear-lyrics-end-early";
const char* NO_LYRICS_NOTE_STORAGE_KEY = "pear-lyrics-no-lyrics-note";
const char* LYRIC_MODE_STORAGE_KEY = "pear-lyrics-mode";
const char* SIDEWAYS_STORAGE_KEY = "pear-lyrics-sideways";
const char* COMMA_BREAK_STORAGE_KEY = "pear-lyrics-comma-break";
const char* LYRIC_THEME_STORAGE_KEY = "pear-lyrics-theme";
const char* UPTEMPO_STORAGE_KEY = "pear-lyrics-uptempo";
const char* AUDIO_SOURCE_STORAGE_KEY = "pear-lyrics-audio-source";

std::string stored(const char* key, const std::string& fallback = "") {
    auto v = storage::get(key);
    return v ? *v : fallback;
}
bool storedTrue(const char* key) { return storage::get(key).value_or("") == "true"; }

// Deterministic pseudo-random in [0, 1), the page's seededRand.
double seededRand(double seed) {
    double x = std::sin(seed * 12.9898) * 43758.5453;
    return x - std::floor(x);
}

void applyWordChaos(SceneWord& w, int lineIndex, int wordIndex) {
    w.tilt = static_cast<float>((seededRand(lineIndex * 97 + wordIndex * 13 + 1) * 2 - 1) * 14);
    w.drift = static_cast<float>((seededRand(lineIndex * 131 + wordIndex * 17 + 50) * 2 - 1) * 26);
    w.restTilt = static_cast<float>((seededRand(lineIndex * 173 + wordIndex * 19 + 90) * 2 - 1) * 3);
    // The page writes these with toFixed(2).
    w.tilt = std::round(w.tilt * 100) / 100;
    w.drift = std::round(w.drift * 100) / 100;
    w.restTilt = std::round(w.restTilt * 100) / 100;
}

// JS string .length (UTF-16 code units).
size_t jsLength(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0) == 0x80) continue;
        n += (c >= 0xF0) ? 2 : 1;
    }
    return n;
}

std::string readTextFile(const std::string& path) {
    std::ifstream in(utf8Path(path), std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

float kbMeasure(const std::string& text) {
    // offsetWidth of a 100px .kb-text span (an integer), / 100.
    float w = text::width(Face::Black, 100, text::upper(text), -0.02f * 100);
    float rounded = std::round(w);
    return (rounded ? rounded : 100) / 100;
}

// ======================================================================= setup

App::App() {
    // Max Line
    {
        double sec = jsParseFloat(stored(MAX_LINE_STORAGE_KEY));
        maxLineMs = std::isnan(sec) || sec < 0 ? 0 : sec * 1000;
        maxLineText = jsString(maxLineMs / 1000);
    }
    // Note Delay
    {
        auto s = storage::get(NOTE_DELAY_STORAGE_KEY);
        double sec = !s ? DEFAULT_NOTE_DELAY_SEC : jsParseFloat(*s);
        noteDelayMs = std::isnan(sec) || sec < 0 ? DEFAULT_NOTE_DELAY_SEC * 1000 : sec * 1000;
        noteDelayText = jsString(noteDelayMs / 1000);
    }
    holdLine = storedTrue(HOLD_LINE_STORAGE_KEY);
    {
        double sec = jsParseFloat(stored(END_EARLY_STORAGE_KEY));
        endEarlyMs = std::isnan(sec) || sec < 0 ? 0 : sec * 1000;
        endEarlyText = jsString(endEarlyMs / 1000);
    }
    noLyricsNote = storedTrue(NO_LYRICS_NOTE_STORAGE_KEY);
    lyricMode = stored(LYRIC_MODE_STORAGE_KEY);
    if (lyricMode.empty()) lyricMode = "word-by-word";
    {
        auto s = storage::get(SIDEWAYS_STORAGE_KEY);
        double pct = s ? jsNumber(*s) : 0;
        double percent = !s || std::isnan(pct) ? 55 : std::max(0.0, std::min(100.0, pct));
        sidewaysChance = percent / 100;
        sidewaysPercent = static_cast<int>(std::round(sidewaysChance * 100));
        // The range input snaps its value to the step (5).
        sidewaysPercent = std::clamp(static_cast<int>(std::round(sidewaysPercent / 5.0) * 5), 0, 100);
    }
    commaBreak = storedTrue(COMMA_BREAK_STORAGE_KEY);
    lyricTheme = stored(LYRIC_THEME_STORAGE_KEY);
    if (lyricTheme.empty()) lyricTheme = "melancholic";

    currentHost = stored(HOST_STORAGE_KEY);
    if (currentHost.empty()) currentHost = "127.0.0.1";
    hostText = currentHost;
    portText = "26538";
    currentPort = portText;
    {
        auto s = storage::get(TIMING_OFFSET_STORAGE_KEY);
        double sec = s ? jsParseFloat(*s) : DEFAULT_LYRICS_LEAD_SEC;
        lyricsLeadMs = std::isnan(sec) ? DEFAULT_LYRICS_LEAD_SEC * 1000 : sec * 1000;
        leadText = jsString(lyricsLeadMs / 1000);
    }

    uptempo = storedTrue(UPTEMPO_STORAGE_KEY);
    audioSource = stored(AUDIO_SOURCE_STORAGE_KEY);
    if (audioSource.empty()) audioSource = audio.supportsSystemAudio() ? "system" : "default";

    lyricsCache::load();
    art::loadCache();
}

void App::start() {
    applyUptempo();
    uptempoChangedAt = -1e9; // no fade-in at launch, only when toggled
    if (startDemo()) return;
    connectPearWebSocket();
    schedulePearPolling();
}

// Demo mode, for screenshots and recordings: PEARLYRICS_DEMO=<file.lrc> plays
// a synthetic track with those lyrics on a loop, through the same path as a
// Pear track (timing, modes, background, bars), without contacting Pear.
// PEARLYRICS_DEMO_ART=<image> sets its cover. Pair it with
// PEARLYRICS_DATA_DIR so your own settings and caches stay untouched.
bool App::startDemo() {
    const char* lrcPath = SDL_getenv("PEARLYRICS_DEMO");
    if (!lrcPath || !*lrcPath) return false;
    auto lines = normalizeLinesForStorage(parseLRCString(readTextFile(lrcPath)));
    if (lines.empty()) {
        SDL_Log("PEARLYRICS_DEMO: no timed lines in %s", lrcPath);
        return false;
    }
    demoMode = true;
    demoStart = nowMs();
    demoDurationSec = std::ceil(lines.back().time / 1000.0) + 4;
    if (const char* art = SDL_getenv("PEARLYRICS_DEMO_ART"); art && *art) demoArtUrl = std::string("file://") + art;
    ordered_json probe = {{"title", "Demo"}, {"artist", "PearLyrics"}, {"videoId", "pearlyrics-demo"}};
    lyricsCache::save(normalizePearState(probe), lines, MANUAL_LRC_SOURCE);
    pearPollTimer = setInterval([this] { pollDemo(); }, 150);
    pollDemo();
    return true;
}

void App::pollDemo() {
    double elapsed = std::fmod((nowMs() - demoStart) / 1000.0, demoDurationSec);
    ordered_json data = {{"title", "Demo"},           {"artist", "PearLyrics"},
                         {"videoId", "pearlyrics-demo"}, {"songDuration", demoDurationSec},
                         {"elapsedSeconds", std::floor(elapsed)}, {"isPaused", false}};
    if (!demoArtUrl.empty()) data["imageSrc"] = demoArtUrl;
    TrackState state = normalizePearState(data);
    updateDebugPanel(&state, "");
    processTrackState(state);
}

float App::containerWidth() const { return std::min(viewW * 0.88f, 980.f); }

// ==================================================================== controls

void App::onMaxLineInput(const std::string& t) {
    maxLineText = t;
    double sec = jsParseFloat(t);
    if (std::isnan(sec)) return; // half-typed or empty: keep the current value
    maxLineMs = sec < 0 ? 0 : sec * 1000;
    storage::set(MAX_LINE_STORAGE_KEY, jsString(maxLineMs / 1000));
    currentLineIndex = -1;
}

void App::onNoteDelayInput(const std::string& t) {
    noteDelayText = t;
    double sec = jsParseFloat(t);
    if (std::isnan(sec)) return;
    noteDelayMs = sec < 0 ? 0 : sec * 1000;
    storage::set(NOTE_DELAY_STORAGE_KEY, jsString(noteDelayMs / 1000));
    currentLineIndex = -1;
}

void App::onHoldLine(bool on) {
    holdLine = on;
    storage::set(HOLD_LINE_STORAGE_KEY, on ? "true" : "false");
    currentLineIndex = -1;
}

void App::onEndEarlyInput(const std::string& t) {
    endEarlyText = t;
    double sec = jsParseFloat(t);
    if (std::isnan(sec)) return;
    endEarlyMs = sec < 0 ? 0 : sec * 1000;
    storage::set(END_EARLY_STORAGE_KEY, jsString(endEarlyMs / 1000));
    currentLineIndex = -1;
}

void App::onNoLyricsNote(bool on) {
    noLyricsNote = on;
    storage::set(NO_LYRICS_NOTE_STORAGE_KEY, on ? "true" : "false");
    currentLineIndex = -1;
}

void App::onLyricMode(const std::string& mode) {
    lyricMode = mode;
    storage::set(LYRIC_MODE_STORAGE_KEY, mode);
    currentLineIndex = -1;
}

void App::onSidewaysInput(int percent) {
    sidewaysPercent = percent;
    sidewaysChance = percent / 100.0;
    storage::set(SIDEWAYS_STORAGE_KEY, std::to_string(percent));
}

void App::onSidewaysChange() { currentLineIndex = -1; }

void App::onCommaBreak(bool on) {
    commaBreak = on;
    storage::set(COMMA_BREAK_STORAGE_KEY, on ? "true" : "false");
    currentLineIndex = -1;
}

void App::onLyricTheme(const std::string& theme) {
    lyricTheme = theme;
    storage::set(LYRIC_THEME_STORAGE_KEY, theme);
    currentLineIndex = -1;
}

void App::onHostInput(const std::string& t) {
    hostText = t;
    applyConnectionSettings();
}

void App::onPortInput(const std::string& t) {
    portText = t;
    applyConnectionSettings();
}

void App::onLeadInput(const std::string& t) {
    leadText = t;
    double sec = jsParseFloat(t);
    if (std::isnan(sec)) return; // Electron saved "NaN" here
    lyricsLeadMs = sec * 1000;
    storage::set(TIMING_OFFSET_STORAGE_KEY, jsString(sec));
    currentLineIndex = -1;
}

void App::onDebug(bool on) { debug = on; }

void App::onUptempo(bool on) {
    uptempo = on;
    storage::set(UPTEMPO_STORAGE_KEY, on ? "true" : "false");
    applyUptempo();
}

void App::onAudioSource(const std::string& value) {
    audioSource = value;
    storage::set(AUDIO_SOURCE_STORAGE_KEY, value);
    if (uptempo) startAudio();
}

void App::onManualLrcFile(const std::string& path) {
    std::vector<LyricLine> lines;
    try {
        lines = parseLRCString(readTextFile(path));
    } catch (...) {
    }
    if (lines.empty()) {
        platform::alert("No timestamped lines (\"[mm:ss.xx] text\") found in this .lrc file.");
        return;
    }
    if (!lastTrackState || lastTrackState->title().empty()) {
        platform::alert("No song is playing yet — wait for the player to report a track, then load the .lrc again.");
        return;
    }
    applyLyrics(lines, *lastTrackState, MANUAL_LRC_SOURCE);
    setLyricsStatus("found");
}

void App::onBackgroundFile(const std::string& path) {
    std::string bytes = readTextFile(path);
    auto image = art::decode(bytes);
    if (!image) return;
    sessionCustomBackground = CustomBg{image, ++customBgSerial};
    applyBackgroundSource("custom:" + std::to_string(customBgSerial), image);
}

void App::onRenderToggle(const std::string& key, bool enabled) {
    if (key == "gpuAcceleration") gpuToggle = enabled;
    else vsyncToggle = enabled;
    const char* label = key == "gpuAcceleration" ? "GPU" : "VSync";
    bool restartNow = platform::confirm(std::string("Restart PearLyrics now to apply the ") + label + " setting?");
    renderSettings::save(key, enabled);
    if (restartNow) {
        storage::flush();
        platform::relaunch();
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        return;
    }
    renderStatusText = "Applies on next launch";
}

// ================================================================ panel text

std::string App::lyricsStatusText() const {
    if (lyricsStatus == "searching") return "Searching for lyrics…";
    if (lyricsStatus == "found") return "Lyrics found";
    if (lyricsStatus == "none") return "No lyrics found for this track";
    return "Waiting for the player…";
}

void App::setLyricsStatus(const std::string& s) { lyricsStatus = s; }

std::string App::gpuStatusLine() const {
    return measuredFps ? renderStatusText + " · " + std::to_string(measuredFps) + " fps" : renderStatusText;
}

void App::setRenderStatus(bool gpuAcceleration, bool vsync, bool onGpu, const std::string& apiName) {
    renderSettingsShown = true;
    gpuToggle = gpuAcceleration;
    vsyncToggle = vsync;
    std::string mode = !gpuAcceleration ? "Software rendering (GPU off)"
                       : onGpu          ? "Rendering on the GPU" + (apiName.empty() ? std::string() : " (" + apiName + ")")
                                        : "GPU unavailable — rendering in software";
    renderStatusText = mode + " · VSync " + (vsync ? "on" : "off");
}

void App::countFrame(double now) {
    if (renderStatusText.empty()) return;
    fpsFrames++;
    if (!fpsWindowStart) fpsWindowStart = now;
    if (now - fpsWindowStart < 1000) return;
    measuredFps = static_cast<int>(std::round(fpsFrames * 1000 / (now - fpsWindowStart)));
    fpsFrames = 0;
    fpsWindowStart = now;
}

// ==================================================================== Pear API

static std::string normalizeApiHost(const std::string& raw) {
    std::string host = raw;
    auto b = host.find_first_not_of(" \t\n\r");
    auto e = host.find_last_not_of(" \t\n\r");
    host = b == std::string::npos ? "" : host.substr(b, e - b + 1);
    std::string lower = host;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    if (lower.rfind("http://", 0) == 0) host = host.substr(7);
    else if (lower.rfind("https://", 0) == 0) host = host.substr(8);
    auto slash = host.find('/');
    if (slash != std::string::npos) host = host.substr(0, slash);
    return host.empty() ? "127.0.0.1" : host;
}

void App::applyConnectionSettings() {
    currentHost = normalizeApiHost(hostText);
    std::string portVal = portText;
    auto b = portVal.find_first_not_of(" \t\n\r");
    portVal = b == std::string::npos ? "" : portVal.substr(b, portVal.find_last_not_of(" \t\n\r") - b + 1);
    if (!portVal.empty()) currentPort = portVal;
    storage::set(HOST_STORAGE_KEY, currentHost);
    resetState();
    connectPearWebSocket();
}

void App::connectPearWebSocket() {
    if (pearWs) {
        pearWs->onClose = nullptr;
        pearWs->close();
        pearWs.reset();
    }
    pearWsConnected = false;

    auto socket = std::make_unique<WebSocketClient>();
    WebSocketClient* raw = socket.get();
    socket->onOpen = [this] {
        pearWsConnected = true;
        schedulePearPolling();
    };
    socket->onMessage = [this](const std::string& data) {
        try {
            handlePearWsMessage(ordered_json::parse(data));
        } catch (...) {
        }
    };
    socket->onClose = [this, raw] {
        if (pearWs.get() != raw) return;
        pearWsConnected = false;
        pearWs.reset();
        schedulePearPolling();
        setTimeout([this] { connectPearWebSocket(); }, PEAR_WS_RECONNECT_MS);
    };
    pearWs = std::move(socket);
    pearWs->connect("ws://" + currentHost + ":" + currentPort + "/api/v1/ws");
}

void App::schedulePearPolling() {
    if (pearPollTimer) clearTimer(pearPollTimer);
    double ms = pearWsConnected ? API_POLL_WS_MS : API_POLL_MS;
    pearPollTimer = setInterval([this] { pollPearAPI(); }, ms);
    pollPearAPI();
}

void App::pollPearAPI() {
    // fetch() calls overlap in the page; one at a time is enough here.
    if (pollInFlight) return;
    pollInFlight = true;
    std::string url = "http://" + currentHost + ":" + currentPort + "/api/v1/song";
    int gen = ++pollGeneration;
    runAsync([this, url, gen] {
        HttpResponse r = httpGet(url, {}, 10000);
        postToMain([this, r, gen] {
            (void)gen;
            pollInFlight = false;
            std::string err;
            ordered_json data;
            if (r.status == 0) err = "Failed to fetch";
            else if (r.status < 200 || r.status >= 300) err = "HTTP " + std::to_string(r.status);
            else {
                try {
                    data = ordered_json::parse(r.body);
                } catch (const std::exception& e) {
                    err = std::string("Unexpected token in JSON: ") + e.what();
                }
            }
            if (!err.empty()) {
                updateDebugPanel(nullptr, err);
                setLyricsStatus("waiting");
                showMessage("Awaiting " + currentHost + ":" + currentPort + "...", 1.6f, 0.4f, true);
                return;
            }
            TrackState state = normalizePearState(data);
            updateDebugPanel(&state, "");
            processTrackState(state);
        });
    });
}

void App::handlePearWsMessage(const ordered_json& msg) {
    if (!msg.is_object()) return;
    std::string type = msg.contains("type") && msg["type"].is_string() ? msg["type"].get<std::string>() : "";
    if (type == "POSITION_CHANGED" && msg.contains("position") && msg["position"].is_number()) {
        if (lastPlayerState) {
            double anchor = smoothedAnchorMs(msg["position"].get<double>() * 1000, true);
            lastPlayerState->raw["elapsedSeconds"] = msg["position"];
            if (lastTrackState) lastTrackState->raw["elapsedSeconds"] = msg["position"];
            playbackAnchorMs = anchor;
            lastSyncWallTime = nowMs();
        }
        return;
    }
    if (type == "PLAYER_STATE_CHANGED") {
        if (lastPlayerState && msg.contains("isPlaying") && msg["isPlaying"].is_boolean()) {
            double anchor = getInterpolatedPlaybackMs();
            if (msg.contains("position") && msg["position"].is_number()) {
                anchor = smoothedAnchorMs(msg["position"].get<double>() * 1000, true);
                lastPlayerState->raw["elapsedSeconds"] = msg["position"];
            }
            lastPlayerState->raw["isPaused"] = !msg["isPlaying"].get<bool>();
            playbackAnchorMs = anchor;
            lastSyncWallTime = nowMs();
        }
        return;
    }
    if (msg.contains("song") && !msg["song"].is_null() &&
        !(msg["song"].is_boolean() && !msg["song"].get<bool>())) {
        ordered_json extra = ordered_json::object();
        if (msg.contains("position")) extra["position"] = msg["position"];
        if (msg.contains("isPlaying")) extra["isPlaying"] = msg["isPlaying"];
        TrackState state = normalizePearState(msg["song"], extra);
        updateDebugPanel(&state, "");
        processTrackState(state);
    }
}

void App::updateDebugPanel(const TrackState* state, const std::string& err) {
    if (!debug) return;
    std::string header = "Pear API: pas de paroles dans /song (métadonnées + sync uniquement).\n"
                         "Source paroles: " + (lastLyricsSource.empty() ? std::string("—") : lastLyricsSource) +
                         "\nWebSocket: " + (pearWsConnected ? "connecté" : "déconnecté") + "\n\n";
    if (!err.empty()) {
        debugText = header + "Offline: " + err;
        return;
    }
    debugText = header + (state ? state->raw.dump(2) : "null");
}

void App::processTrackState(TrackState state) {
    lastTrackState = state;
    std::string trackIdentifier = !state.videoId().empty() ? state.videoId() : state.title() + "|" + state.artist();

    if (trackIdentifier != currentTrackId) {
        resetPlaybackState();
        currentTrackId = trackIdentifier;
        currentBackgroundKey.clear();
        lastLyricsSource.clear();
        auto lines = lyricsCache::get(state);
        cachedLyrics = lines.empty() ? nullptr : std::make_shared<const std::vector<LyricLine>>(std::move(lines));
    }

    resolveAndCacheCover(state);

    bool noLyrics = !cachedLyrics || cachedLyrics->empty();
    if (noLyrics && !isFetchingFallback && !fallbackFailed && !state.title().empty()) {
        fetchOnlineSyncedFallback(state);
        setLyricsStatus("searching");
        if (noLyricsNote) showNoLyricsNote();
        else showMessage("Searching synced lyrics...", 2.2f, 0.6f, true);
        return;
    }
    if (!cachedLyrics || cachedLyrics->empty()) {
        if (isFetchingFallback) return;
        lastPlayerState.reset();
        setLyricsStatus("none");
        if (noLyricsNote) showNoLyricsNote();
        else showMessage("No synced lines found for this track", 2.2f, 0.4f, false);
        return;
    }
    setLyricsStatus("found");
    syncPlaybackAnchor(state);
}

// ====================================================================== lyrics

void App::applyLyrics(const std::vector<LyricLine>& lines, const TrackState& state, const std::string& source) {
    cachedLyrics = std::make_shared<const std::vector<LyricLine>>(normalizeLinesForStorage(lines));
    lastLyricsSource = source;
    resetPlaybackState();
    lyricsCache::save(state, *cachedLyrics, source);
}

void App::fetchOnlineSyncedFallback(const TrackState& state) {
    isFetchingFallback = true;
    if (lastLyricsSource == MANUAL_LRC_SOURCE) {
        isFetchingFallback = false;
        return;
    }
    auto cached = lyricsCache::get(state);
    if (!cached.empty()) {
        applyLyrics(cached, state, "cache");
        isFetchingFallback = false;
        return;
    }
    int token = ++lyricsFetchToken;
    std::string trackId = currentTrackId;
    runAsync([this, state, token, trackId] {
        std::optional<std::string> synced;
        bool failed = false;
        try {
            synced = findSyncedLyrics(state);
        } catch (...) {
            failed = true;
        }
        postToMain([this, state, token, trackId, synced, failed] {
            auto isCurrent = [&] { return token == lyricsFetchToken && trackId == currentTrackId; };
            if (failed) {
                if (isCurrent()) {
                    fallbackFailed = true;
                    setTimeout([this, trackId] {
                        if (trackId == currentTrackId && (!cachedLyrics || cachedLyrics->empty())) fallbackFailed = false;
                    }, LYRICS_RETRY_MS);
                }
            } else if (synced) {
                auto lines = parseLRCString(*synced);
                if (!isCurrent()) lyricsCache::save(state, lines, "lrclib");
                else if (lastLyricsSource != MANUAL_LRC_SOURCE) applyLyrics(lines, state, "lrclib");
            } else if (isCurrent()) {
                fallbackFailed = true;
            }
            if (isCurrent()) isFetchingFallback = false;
        });
    });
}

void App::resetPlaybackState() {
    currentLineIndex = -1;
    isFetchingFallback = false;
    fallbackFailed = false;
    lastPlayerState.reset();
    lastSyncWallTime = 0;
    playbackAnchorMs = 0;
    clearWbwTimers();
    wbwLineIndex = -1;
}

void App::resetState() {
    currentTrackId.clear();
    currentBackgroundKey.clear();
    cachedLyrics.reset();
    lastLyricsSource.clear();
    resetPlaybackState();
}

void App::syncPlaybackAnchor(const TrackState& state) {
    bool sameTrack = lastPlayerState && buildCacheKey(*lastPlayerState) == buildCacheKey(state);
    double anchor = smoothedAnchorMs(getPlaybackMs(state), sameTrack);
    lastPlayerState = state;
    playbackAnchorMs = anchor;
    lastSyncWallTime = nowMs();
}

// Pear reports the position in whole seconds, rounded down, so the real
// position is anywhere in [reported, reported + 1s). Re-anchoring the clock
// to the reported value on every poll threw it back by up to a second, and a
// line that had just started could hand back to the previous one for an
// instant (the Electron app did this too). Keep the running clock while it
// is still inside that window; move forward when it fell behind; only jump
// back for a real seek.
// PEARLYRICS_TRACE_TIMING=1 logs clock corrections and line changes.
static bool traceTiming() {
    static const bool on = SDL_getenv("PEARLYRICS_TRACE_TIMING") != nullptr;
    return on;
}

double App::smoothedAnchorMs(double reportedMs, bool sameTrack) {
    if (!sameTrack || !lastPlayerState) return reportedMs;
    constexpr double SEEK_JUMP_MS = 2500;
    double predicted = getInterpolatedPlaybackMs();
    if (traceTiming())
        SDL_Log("[timing] report %.0f, clock %.0f (%+.0f)", reportedMs, predicted, predicted - reportedMs);
    bool wholeSeconds = std::fmod(reportedMs, 1000.0) == 0;
    double window = wholeSeconds ? 1000 : 250;
    if (std::fabs(predicted - reportedMs) > SEEK_JUMP_MS) return reportedMs; // seek
    if (predicted < reportedMs) return reportedMs;                           // behind: catch up
    if (predicted < reportedMs + window) return predicted;                   // consistent: keep
    return reportedMs + window - 1;                                          // drifted ahead
}

double App::getInterpolatedPlaybackMs() {
    if (!lastPlayerState) return 0;
    if (isPlayerPaused(*lastPlayerState)) return playbackAnchorMs;
    return playbackAnchorMs + (nowMs() - lastSyncWallTime);
}

double App::getSyncMs(double progressMs) const { return std::max(0.0, progressMs + lyricsLeadMs); }

// ============================================================== line timing

double App::getLineAvailableMs(const std::vector<LyricLine>& lines, size_t index) {
    double start = lines[index].time;
    if (index + 1 < lines.size()) return lines[index + 1].time - start;
    auto durationSec = lastPlayerState ? getTrackDurationSec(*lastPlayerState) : std::nullopt;
    if (durationSec) return std::max(LAST_LINE_FALLBACK_MS, *durationSec * 1000.0 - start);
    return LAST_LINE_FALLBACK_MS;
}

double App::getLineBudgetMs(double availableMs) const {
    return maxLineMs > 0 ? std::min(availableMs, maxLineMs) : availableMs;
}

double App::getWordSlotMs(double availableMs, size_t wordCount) {
    return std::max(80.0, std::min(MAX_WORD_SLOT_MS, availableMs / static_cast<double>(wordCount)));
}

const std::vector<LyricLine>& App::getDisplayLyrics() {
    auto& memo = displayMemo;
    if (memo.valid && memo.source == cachedLyrics.get() && memo.commaBreak == commaBreak &&
        memo.maxLineMs == maxLineMs)
        return memo.lines;
    std::vector<LyricLine> lines;
    if (commaBreak) {
        const auto& src = *cachedLyrics;
        for (size_t i = 0; i < src.size(); i++) {
            auto words = text::splitWords(src[i].text);
            double start = src[i].time;
            double availableMs = getLineAvailableMs(src, i);
            double slotMs = getWordSlotMs(getLineBudgetMs(availableMs), words.empty() ? 1 : words.size());
            size_t segStart = 0;
            for (size_t w = 0; w < words.size(); w++) {
                if ((!words[w].empty() && words[w].back() == ',') || w == words.size() - 1) {
                    std::string seg;
                    for (size_t k = segStart; k <= w; k++) seg += (k > segStart ? " " : "") + words[k];
                    lines.push_back({start + static_cast<double>(segStart) * slotMs, seg});
                    segStart = w + 1;
                }
            }
        }
    } else {
        lines = *cachedLyrics;
    }
    memo = {cachedLyrics.get(), commaBreak, maxLineMs, std::move(lines), true};
    return memo.lines;
}

void App::renderTimestamps(double progressMs) {
    double syncMs = getSyncMs(progressMs);
    const auto& lines = getDisplayLyrics();

    int activeIndex = -1;
    for (size_t i = 0; i < lines.size(); i++) {
        if (syncMs >= lines[i].time) activeIndex = static_cast<int>(i);
        else break;
    }
    if (activeIndex == -1) {
        if (currentLineIndex != -2) {
            currentLineIndex = -2;
            clearWbwTimers();
            wbwLineIndex = -2;
            showInstrumentalIcon(-2);
        }
        return;
    }
    if (activeIndex == currentLineIndex) {
        lastRenderSyncMs = syncMs;
        return;
    }
    // Never step back to an earlier line unless time really went back (a
    // seek): a small backwards wobble of the clock must not re-show the
    // previous line.
    constexpr double SEEK_BACK_MS = 1500;
    bool backwards = currentLineIndex >= 0 && activeIndex < currentLineIndex;
    double wentBack = lastRenderSyncMs - syncMs;
    lastRenderSyncMs = syncMs;
    if (backwards && wentBack < SEEK_BACK_MS) {
        if (traceTiming()) SDL_Log("[timing] held line %d (clock wanted %d, %.0f ms back)", currentLineIndex, activeIndex, wentBack);
        return;
    }
    if (traceTiming()) SDL_Log("[timing] line %d -> %d at %.0f ms", currentLineIndex, activeIndex, syncMs);

    std::string text = lines[static_cast<size_t>(activeIndex)].text;
    if (text.empty()) return;
    double availableMs = getLineAvailableMs(lines, static_cast<size_t>(activeIndex));
    currentLineIndex = activeIndex;
    pulseBackground();
    startWordByWord(text, availableMs, activeIndex);
}

void App::clearWbwTimers() {
    for (int t : wbwTimers) clearTimer(t);
    wbwTimers.clear();
}

void App::startWordByWord(const std::string& textString, double availableMs, int lineIndex) {
    clearWbwTimers();
    wbwLineIndex = lineIndex;
    if (lyricMode != "instagram") scene.clear();

    auto words = text::splitWords(textString);
    if (words.empty()) return;

    double lineEndMs = endEarlyMs > 0 ? std::max(std::min(availableMs, MIN_LINE_MS), availableMs - endEarlyMs)
                                      : availableMs;
    double slotMs = getWordSlotMs(getLineBudgetMs(lineEndMs), words.size());
    double burstMs = std::max(120.0, std::min(500.0, slotMs * 0.85));
    double lineMs = std::max(160.0, std::min(1300.0, slotMs * 0.95));

    if (lyricMode == "instagram") {
        showKineticBlock(words, slotMs, lineIndex);
    } else {
        for (size_t index = 0; index < words.size(); index++) {
            int t = setTimeout([this, words, index, burstMs, lineMs, lineIndex] {
                if (wbwLineIndex != lineIndex) return;
                if (lyricMode == "build-up") showBuildUp(words, index, burstMs, lineMs, lineIndex);
                else showSingleWord(words[index], burstMs, lineMs, lineIndex, static_cast<int>(index));
            }, static_cast<double>(index) * slotMs);
            wbwTimers.push_back(t);
        }
    }

    double wordsEndMs = static_cast<double>(words.size()) * slotMs;
    double iconDelay = std::numeric_limits<double>::infinity();
    if (maxLineMs > 0 && lineEndMs > maxLineMs) iconDelay = std::max(wordsEndMs, maxLineMs) + noteDelayMs;
    else if (lineEndMs - wordsEndMs > INSTRUMENTAL_GAP_MS) iconDelay = wordsEndMs + noteDelayMs;
    bool showsIcon = !holdLine && iconDelay < lineEndMs;
    if (showsIcon) {
        wbwTimers.push_back(setTimeout([this, lineIndex] {
            if (wbwLineIndex != lineIndex) return;
            showInstrumentalIcon(lineIndex);
        }, iconDelay));
    }
    if (!holdLine && !showsIcon && lineEndMs < availableMs) {
        wbwTimers.push_back(setTimeout([this, lineIndex] {
            if (wbwLineIndex != lineIndex) return;
            // firstElementChild: the line, or the block stage.
            if (scene.kind == Scene::Line && !scene.line.out) {
                scene.line.out = true;
                scene.line.outStart = nowMs();
            } else if (scene.kind == Scene::Kb && !scene.kb.out) {
                scene.kb.out = true;
                scene.kb.outStart = nowMs();
            }
        }, lineEndMs));
    }
}

void App::showMessage(const std::string& text, float fontRem, float opacity, bool pulse) {
    // Electron rebuilt the element on every poll, restarting the pulse; keep
    // the running animation when the message hasn't changed.
    if (scene.kind == Scene::Line && scene.line.isMessage && scene.line.message == text &&
        scene.line.pulse == pulse && scene.line.messageOpacity == opacity)
        return;
    scene.clear();
    scene.kind = Scene::Line;
    SceneLine& l = scene.line;
    l.start = nowMs();
    l.isMessage = true;
    l.message = text;
    l.messageFontPx = fontRem * 16;
    l.messageOpacity = opacity;
    l.pulse = pulse;
}

void App::showInstrumentalIcon(int lineIndex) {
    scene.clear();
    scene.kind = Scene::Line;
    SceneLine& l = scene.line;
    l.start = nowMs();
    l.live = true;
    l.icon = true;
    l.glowMs = 900;
    SceneWord w;
    w.text = "♪";
    w.start = l.start;
    w.burstMs = 500;
    applyWordChaos(w, lineIndex, 0);
    l.words.push_back(w);
}

void App::showNoLyricsNote() {
    if (scene.kind == Scene::Line && scene.line.icon && scene.line.noLyricsMarker) return;
    showInstrumentalIcon(-3);
    scene.line.noLyricsMarker = true;
}

void App::showSingleWord(const std::string& word, double burstMs, double lineMs, int lineIndex, int wordIndex) {
    scene.clear();
    scene.kind = Scene::Line;
    SceneLine& l = scene.line;
    l.start = nowMs();
    l.live = true;
    l.glowMs = lineMs;
    SceneWord w;
    w.text = word;
    w.start = l.start;
    w.burstMs = burstMs;
    applyWordChaos(w, lineIndex, wordIndex);
    l.words.push_back(w);
}

void App::showBuildUp(const std::vector<std::string>& words, size_t revealedUpTo, double burstMs, double lineMs,
                      int lineIndex) {
    scene.clear();
    scene.kind = Scene::Line;
    SceneLine& l = scene.line;
    l.start = nowMs();
    l.live = true;
    l.glowMs = lineMs;
    for (size_t index = 0; index <= revealedUpTo; index++) {
        SceneWord w;
        w.text = words[index];
        w.start = l.start;
        applyWordChaos(w, lineIndex, static_cast<int>(index));
        if (index < revealedUpTo) w.revealed = true;
        else w.burstMs = burstMs;
        l.words.push_back(w);
    }
}

// ------------------------------------------------------------ Instagram block

namespace {

struct KbWordRef {
    std::string text;
    int index;
};
using KbRow = std::vector<KbWordRef>;

std::string kbRowText(const KbRow& row) {
    std::string s;
    for (size_t i = 0; i < row.size(); i++) s += (i ? " " : "") + row[i].text;
    return s;
}

std::vector<KbRow> kbGroupRows(const std::vector<std::string>& words) {
    std::string joined;
    for (size_t i = 0; i < words.size(); i++) joined += (i ? " " : "") + words[i];
    size_t total = jsLength(joined);
    double target = std::max(4.0, std::round(std::sqrt(static_cast<double>(total)) * 1.35));
    std::vector<KbRow> rows;
    KbRow row;
    for (size_t i = 0; i < words.size(); i++) {
        std::string candidate = kbRowText(row);
        candidate += (row.empty() ? "" : " ") + words[i];
        if (!row.empty() && static_cast<double>(jsLength(candidate)) > target) {
            rows.push_back(row);
            row.clear();
        }
        row.push_back({words[i], static_cast<int>(i)});
    }
    if (!row.empty()) rows.push_back(row);
    if (rows.size() > 1 && jsLength(kbRowText(rows.back())) <= 3) {
        KbRow last = rows.back();
        rows.pop_back();
        rows.back().insert(rows.back().end(), last.begin(), last.end());
    }
    return rows;
}

} // namespace

void App::showKineticBlock(const std::vector<std::string>& words, double slotMs, int lineIndex) {
    float size = std::min({containerWidth() > 0 ? containerWidth() : 600.f, viewH * 0.62f, 620.f});
    double now = nowMs();

    if (scene.kind != Scene::Kb) {
        scene.clear();
        scene.kind = Scene::Kb;
    }
    KbStage& stage = scene.kb;
    stage.out = false;
    stage.height = size;

    static const int DIRS[4][2] = {{0, 1}, {0, -1}, {1, 0}, {-1, 0}};
    const int* d = DIRS[static_cast<int>(std::floor(seededRand(lineIndex * 53 + 11) * 4))];
    float dx = static_cast<float>(d[0]), dy = static_cast<float>(d[1]);
    double spin = seededRand(lineIndex * 61 + 5);
    float rot = static_cast<float>(spin < 0.3 ? (spin < 0.15 ? -90 : 90) : (spin * 2 - 1) * 6);
    float dist = size * 0.7f;

    for (auto& old : stage.blocks) {
        if (old.out) continue;
        old.outX = -dx * dist;
        old.outY = -dy * dist;
        old.outRot = -rot * 0.5f;
        old.out = true;
        old.outStart = now;
    }
    // Blocks are removed 550 ms after they start leaving.
    {
        double cutoff = now;
        setTimeout([this, cutoff] {
            if (scene.kind != Scene::Kb) return;
            auto& b = scene.kb.blocks;
            b.erase(std::remove_if(b.begin(), b.end(), [&](const KbBlock& k) { return k.out && k.outStart <= cutoff; }),
                    b.end());
        }, 550);
    }

    // kbLayout
    std::vector<KbRow> rows = kbGroupRows(words);
    float gap = size * 0.03f;
    float maxFont = size * 0.42f;
    bool hasCol = false;
    bool colLeft = false;
    KbRow col;
    double roll = seededRand(lineIndex * 41 + 7);
    if (rows.size() >= 2 && roll < sidewaysChance) {
        colLeft = roll < sidewaysChance / 2;
        hasCol = true;
        if (colLeft) {
            col = rows.front();
            rows.erase(rows.begin());
        } else {
            col = rows.back();
            rows.pop_back();
        }
    }
    std::vector<float> widths;
    for (auto& r : rows) widths.push_back(kbMeasure(kbRowText(r)));
    float colLen = hasCol ? kbMeasure(kbRowText(col)) : 0;
    float colW = hasCol ? size * 0.2f : 0;
    std::vector<float> fonts;
    float stackH = 0, colFont = 0;
    for (int i = 0; i < 4; i++) {
        float innerW = size - (hasCol ? colW + gap : 0);
        fonts.clear();
        for (float w : widths) fonts.push_back(std::min(maxFont, innerW / w));
        stackH = 0;
        for (float f : fonts) stackH += f * KB_LINE_HEIGHT;
        if (!hasCol) break;
        colFont = std::min(maxFont, stackH / colLen);
        colW = colFont * KB_LINE_HEIGHT;
    }
    // Fonts are written with toFixed(2).
    for (auto& f : fonts) f = std::round(f * 100) / 100;
    colFont = std::round(colFont * 100) / 100;

    KbBlock block;
    block.start = now;
    block.inX = dx * dist;
    block.inY = dy * dist;
    block.inRot = rot;
    block.gap = gap;
    block.size = size;
    block.stackH = stackH;
    block.hasCol = hasCol;
    block.colLeft = colLeft;
    block.colFont = colFont;
    block.spans.resize(words.size());
    for (size_t i = 0; i < rows.size(); i++) {
        KbRowLayout rl;
        rl.font = fonts[i];
        for (auto& w : rows[i]) {
            rl.spans.push_back(w.index);
            block.spans[static_cast<size_t>(w.index)].text = text::upper(w.text);
        }
        block.rows.push_back(rl);
    }
    if (hasCol) {
        block.col.font = colFont;
        for (auto& w : col) {
            block.col.spans.push_back(w.index);
            block.spans[static_cast<size_t>(w.index)].text = text::upper(w.text);
        }
    }
    stage.blocks.push_back(std::move(block));
    double blockStart = now;

    for (size_t index = 0; index < words.size(); index++) {
        wbwTimers.push_back(setTimeout([this, lineIndex, index, blockStart] {
            if (wbwLineIndex != lineIndex) return;
            if (scene.kind != Scene::Kb) return;
            for (auto& b : scene.kb.blocks) {
                if (b.start != blockStart) continue;
                if (index < b.spans.size() && !b.spans[index].on) {
                    b.spans[index].on = true;
                    b.spans[index].onStart = nowMs();
                }
            }
        }, static_cast<double>(index) * slotMs));
    }
}

void App::pulseBackground() {
    bgPulseClass = true;
    bgPulseStart = nowMs();
}

// ============================================================ background art

void App::setPalette(const sk_sp<SkImage>& image) {
    if (auto p = art::paletteFrom(image)) {
        palette = *p;
        paletteFromAlbum = true;
    }
}

void App::applyBackgroundSource(const std::string& id, sk_sp<SkImage> image) {
    if (!image) return;
    appliedBackgroundId = id;
    if (bgImage != image) {
        bgPrevImage = bgImage;
        bgImage = image;
        bgFadeStart = nowMs();
    }
    setPalette(image);
}

void App::applyBackgroundUrl(const std::string& url) {
    std::string id = "url:" + url;
    if (id == requestedBackgroundId) return;
    requestedBackgroundId = id;
    art::loadUrl(url, [this, id](sk_sp<SkImage> img, const std::string&) {
        if (requestedBackgroundId == id) applyBackgroundSource(id, img);
    });
}

void App::resolveAndCacheCover(const TrackState& state) {
    if (sessionCustomBackground) {
        std::string id = "custom:" + std::to_string(sessionCustomBackground->serial);
        if (requestedBackgroundId != id) {
            requestedBackgroundId = id;
            applyBackgroundSource(id, sessionCustomBackground->image);
        }
        return;
    }
    std::string key = buildCacheKey(state);
    auto coverUrl = extractCoverUrl(state);
    if (!coverUrl) return;
    auto cached = art::getCached(key);

    // A cached copy is the same picture as the URL; use it straight away
    // (it also works offline), else load the URL.
    auto apply = [this](const std::string& url, const std::string& bytes) {
        std::string id = "url:" + url;
        if (id == requestedBackgroundId) return;
        if (!bytes.empty()) {
            if (auto img = art::decode(bytes)) {
                requestedBackgroundId = id;
                applyBackgroundSource(id, img);
                return;
            }
        }
        applyBackgroundUrl(url);
    };

    if (key == currentBackgroundKey && cached && cached->url == *coverUrl) {
        apply(*coverUrl, cached->bytes);
        return;
    }
    currentBackgroundKey = key;
    apply(*coverUrl, cached && cached->url == *coverUrl ? cached->bytes : std::string());

    if (cached && cached->url == *coverUrl && !cached->bytes.empty()) {
        art::saveCached(key, cached->url, cached->bytes);
        return;
    }
    art::saveCached(key, *coverUrl, "");

    std::string url = *coverUrl;
    art::loadUrl(url, [this, key, url](sk_sp<SkImage> img, const std::string& bytes) {
        if (!img || bytes.empty() || bytes.size() > art::ART_MAX_BLOB_BYTES) return;
        art::saveCached(key, url, bytes);
        if (currentBackgroundKey == key && !sessionCustomBackground) {
            std::string id = "url:" + url;
            requestedBackgroundId = id;
            applyBackgroundSource(id, img);
        }
    });
}

// ===================================================================== Uptempo

void App::applyUptempo() {
    uptempoChangedAt = nowMs();
    if (uptempo) {
        audioOptions = audio.sources(audioSource);
        startAudio();
    } else {
        audio.stop();
        uptempoStatus.clear();
    }
}

void App::startAudio() {
    audio.start(audioSource, [this](const std::string& s) { uptempoStatus = s; });
    if (audio.running()) audioOptions = audio.sources(audioSource);
}

// ======================================================================= frame

void App::frame(double now) {
    if (cachedLyrics && !cachedLyrics->empty() && lastPlayerState) renderTimestamps(getInterpolatedPlaybackMs());
    if (uptempo) {
        if (audio.consumeDisconnected()) uptempoStatus = "Audio source disconnected";
        audio.update(now);
    }
    countFrame(now);
}
