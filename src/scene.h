// What #lyrics-target holds: the same element tree app.js builds with
// innerHTML / createElement, as plain data with each CSS animation's start
// time. app.cpp edits it exactly where app.js edits the DOM; stage.cpp
// draws it with the style.css animations.
#pragma once

#include <string>
#include <vector>

// <span class="lyric-word">
struct SceneWord {
    std::string text;
    double start = 0;        // when the element was inserted (animations start)
    double burstMs = 500;    // wordBurst duration (style.animationDuration)
    double shineMs = 1800;   // wordShine duration
    float tilt = 0, drift = 0, restTilt = 0; // --word-tilt/-drift/-rest-tilt
    bool revealed = false;   // .lyric-word--revealed (Build-Up)
};

// <div class="lyric-line ..."> holding words, or a text message.
struct SceneLine {
    double start = 0;
    double glowMs = 1300;    // lineGlow duration (style.animationDuration)
    bool live = false;       // .lyric-line--live
    bool icon = false;       // .instrumental-icon
    bool noLyricsMarker = false; // data-no-lyrics
    bool out = false;        // .lyric-line--out (End Early fade)
    double outStart = 0;
    std::vector<SceneWord> words;

    // Text-only lines (status messages).
    bool isMessage = false;
    std::string message;
    float messageFontPx = 0;
    float messageOpacity = 1; // inline opacity
    bool pulse = false;       // .animation-pulse
};

// Instagram block mode.
struct KbSpan {
    std::string text;      // already uppercase
    bool on = false;       // .kb-word--on
    double onStart = 0;
};

struct KbRowLayout {
    std::vector<int> spans; // indexes into KbBlock::spans
    float font = 0;
};

struct KbBlock {
    double start = 0;
    float inX = 0, inY = 0, inRot = 0;     // --kb-x / --kb-y / --kb-rot
    bool out = false;                       // .kb-block--out
    double outStart = 0;
    float outX = 0, outY = 0, outRot = 0;   // --kb-out-*
    std::vector<KbSpan> spans;
    std::vector<KbRowLayout> rows;
    bool hasCol = false;
    KbRowLayout col;
    bool colLeft = false;
    float stackH = 0, colFont = 0, gap = 0, size = 0;
};

struct KbStage {
    float height = 0;
    std::vector<KbBlock> blocks;
    bool out = false;
    double outStart = 0;
};

struct Scene {
    enum Kind { Empty, Line, Kb } kind = Empty;
    SceneLine line;
    KbStage kb;

    void clear() {
        kind = Empty;
        line = SceneLine{};
        kb = KbStage{};
    }
};
