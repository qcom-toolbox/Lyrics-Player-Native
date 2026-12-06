// The app's state and behaviour: a port of app.js (Pear player API and
// WebSocket, LRCLIB lookup, manual .lrc, line timing, the lyric modes,
// album-colour theming and Uptempo). Drawing lives in stage.cpp, the
// control panel in panel.cpp.
#pragma once

#include "art.h"
#include "audio.h"
#include "lyrics.h"
#include "net.h"
#include "scene.h"

#include "include/core/SkImage.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class App {
public:
    App();
    void start();
    // Once per frame, after timers: renderLoop's work before painting.
    void frame(double now);

    // Viewport in CSS px (logical points).
    float viewW = 1000, viewH = 600;

    // ---- settings (localStorage-backed) ----
    std::string currentHost;
    std::string currentPort = "26538";
    double lyricsLeadMs = 1000;
    double maxLineMs = 0;
    double noteDelayMs = 1500;
    double endEarlyMs = 0;
    bool holdLine = false;
    bool noLyricsNote = false;
    std::string lyricMode = "word-by-word";
    double sidewaysChance = 0.55;
    bool commaBreak = false;
    std::string lyricTheme = "melancholic";
    bool uptempo = false;
    std::string audioSource;
    bool debug = false;

    // Raw text of the number/text fields, as the page shows them.
    std::string hostText, portText, leadText, maxLineText, noteDelayText, endEarlyText;
    int sidewaysPercent = 55;

    // Change handlers, one per control (the page's event listeners).
    void onHostInput(const std::string& text);
    void onPortInput(const std::string& text);
    void onLeadInput(const std::string& text);
    void onMaxLineInput(const std::string& text);
    void onNoteDelayInput(const std::string& text);
    void onEndEarlyInput(const std::string& text);
    void onNoLyricsNote(bool on);
    void onHoldLine(bool on);
    void onLyricMode(const std::string& mode);
    void onSidewaysInput(int percent);
    void onSidewaysChange();
    void onCommaBreak(bool on);
    void onLyricTheme(const std::string& theme);
    void onUptempo(bool on);
    void onAudioSource(const std::string& value);
    void onDebug(bool on);
    void onManualLrcFile(const std::string& path);
    void onBackgroundFile(const std::string& path);
    void onRenderToggle(const std::string& key, bool enabled);

    // ---- what the panel shows ----
    std::string lyricsStatus = "waiting"; // waiting | searching | found | none
    std::string lyricsStatusText() const;
    std::string uptempoStatus;
    std::vector<AudioSourceOption> audioOptions;
    std::string debugText = "Awaiting data stream...";
    bool renderSettingsShown = false;
    bool gpuToggle = true, vsyncToggle = true;
    std::string renderStatusText;
    int measuredFps = 0;
    std::string gpuStatusLine() const;
    void setRenderStatus(bool gpuAcceleration, bool vsync, bool onGpu, const std::string& apiName = "");

    // ---- what the stage draws ----
    Scene scene;
    Palette palette = Palette::defaults();
    bool paletteFromAlbum = false;
    sk_sp<SkImage> bgImage, bgPrevImage;   // background cross-fade
    double bgFadeStart = -1e9;
    double bgPulseStart = -1e9;            // vivid beat pulse (.bg-pulse)
    bool bgPulseClass = false;
    double uptempoChangedAt = -1e9;        // canvas opacity transition
    Audio audio;

    bool vivid() const { return lyricTheme == "vivid"; }
    // .lyrics-container width (88%, max 980).
    float containerWidth() const;

private:
    // Pear API
    void connectPearWebSocket();
    void schedulePearPolling();
    void pollPearAPI();
    void handlePearWsMessage(const ordered_json& msg);
    void processTrackState(TrackState state);
    void applyConnectionSettings();
    void updateDebugPanel(const TrackState* state, const std::string& err);

    // Lyrics
    void applyLyrics(const std::vector<LyricLine>& lines, const TrackState& state, const std::string& source);
    void fetchOnlineSyncedFallback(const TrackState& state);
    void setLyricsStatus(const std::string& status);
    void resetPlaybackState();
    void resetState();
    void syncPlaybackAnchor(const TrackState& state);
    bool startDemo();
    void pollDemo();
    double smoothedAnchorMs(double reportedMs, bool sameTrack);
    double getInterpolatedPlaybackMs();
    double getSyncMs(double progressMs) const;

    // Timing + modes
    const std::vector<LyricLine>& getDisplayLyrics();
    double getLineAvailableMs(const std::vector<LyricLine>& lines, size_t index);
    double getLineBudgetMs(double availableMs) const;
    static double getWordSlotMs(double availableMs, size_t wordCount);
    void renderTimestamps(double progressMs);
    void clearWbwTimers();
    void startWordByWord(const std::string& text, double availableMs, int lineIndex);
    void showInstrumentalIcon(int lineIndex);
    void showNoLyricsNote();
    void showSingleWord(const std::string& word, double burstMs, double lineMs, int lineIndex, int wordIndex);
    void showBuildUp(const std::vector<std::string>& words, size_t revealedUpTo, double burstMs, double lineMs,
                     int lineIndex);
    void showKineticBlock(const std::vector<std::string>& words, double slotMs, int lineIndex);
    void showMessage(const std::string& text, float fontRem, float opacity, bool pulse);
    void pulseBackground();

    // Background + palette
    void resolveAndCacheCover(const TrackState& state);
    void applyBackgroundSource(const std::string& id, sk_sp<SkImage> image);
    void applyBackgroundUrl(const std::string& url);
    void setPalette(const sk_sp<SkImage>& image);

    // Uptempo
    void applyUptempo();
    void startAudio();

    // state (app.js globals)
    std::string currentTrackId;
    std::shared_ptr<const std::vector<LyricLine>> cachedLyrics;
    int currentLineIndex = -1;
    bool isFetchingFallback = false;
    bool fallbackFailed = false;
    std::optional<TrackState> lastPlayerState;
    double lastSyncWallTime = 0;
    double playbackAnchorMs = 0;    // position at lastSyncWallTime (smoothed, see smoothedAnchorMs)
    double lastRenderSyncMs = 0;
    // Demo mode (PEARLYRICS_DEMO=<file.lrc>): a synthetic track instead of Pear.
    bool demoMode = false;
    double demoStart = 0, demoDurationSec = 0;
    std::string demoArtUrl;    // syncMs of the previous renderTimestamps call
    struct CustomBg {
        sk_sp<SkImage> image;
        int serial;
    };
    std::optional<CustomBg> sessionCustomBackground;
    int customBgSerial = 0;
    std::string currentBackgroundKey;
    std::string appliedBackgroundId;
    std::string requestedBackgroundId;
    std::unique_ptr<WebSocketClient> pearWs;
    bool pearWsConnected = false;
    int pearPollTimer = 0;
    bool pollInFlight = false;
    int pollGeneration = 0;
    std::string lastLyricsSource;
    std::optional<TrackState> lastTrackState;
    std::vector<int> wbwTimers;
    int wbwLineIndex = -1;
    int lyricsFetchToken = 0;
    int wsReconnectTimer = 0;

    struct DisplayMemo {
        const void* source = nullptr;
        bool commaBreak = false;
        double maxLineMs = 0;
        std::vector<LyricLine> lines;
        bool valid = false;
    } displayMemo;

    double fpsWindowStart = 0;
    int fpsFrames = 0;
    void countFrame(double now);
};

float kbMeasure(const std::string& upperText); // width at 1px
