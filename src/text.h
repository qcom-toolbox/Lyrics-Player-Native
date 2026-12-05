// Text: the fonts the Electron app's CSS asks for, HarfBuzz shaping with
// font fallback (like Chrome), and CSS letter-spacing. Shaped text is
// cached, so drawing the same word every frame costs one blob draw.
#pragma once

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkPaint.h"
#include "include/core/SkTextBlob.h"
#include "include/core/SkTypeface.h"

#include <string>
#include <vector>

enum class Face {
    Black,      // system-ui 900 (lyrics, Instagram block)
    Medium,     // system-ui 500 (panel labels)
    Regular,    // system-ui 400 (tooltips, status lines)
    Bold,       // system-ui 700 (inputs, selects)
    UiMonoBold, // ui-monospace bold (API host field)
    Courier,    // 'Courier New' (debug JSON)
    Mono,       // monospace (debug title)
};

struct Shaped {
    sk_sp<SkTextBlob> blob; // origin at the left end of the baseline
    float width = 0;        // advance including letter-spacing after every character
};

namespace text {

void init();
sk_sp<SkFontMgr> fontMgr();
SkFont font(Face face, float size);

// Font ascent/descent (positive values), as CSS uses for line boxes.
struct Metrics {
    float ascent;
    float descent;
};
Metrics metrics(Face face, float size);

// letterSpacing in px (CSS letter-spacing already resolved from em).
const Shaped& shape(Face face, float size, const std::string& utf8, float letterSpacing = 0);
inline float width(Face face, float size, const std::string& utf8, float letterSpacing = 0) {
    return shape(face, size, utf8, letterSpacing).width;
}

// Baseline offset from the top of a CSS line box of the given line-height.
float baselineInLineBox(Face face, float size, float lineHeight);

void draw(SkCanvas* canvas, Face face, float size, const std::string& utf8, float x, float baseline,
          const SkPaint& paint, float letterSpacing = 0);

// Wraps like CSS `white-space: normal` (breaks at spaces), or anywhere with
// breakAll (`word-break: break-all`). Hard newlines always break.
std::vector<std::string> wrap(Face face, float size, const std::string& utf8, float maxWidth,
                              float letterSpacing = 0, bool breakAll = false);

// CSS text-transform: uppercase.
std::string upper(const std::string& utf8);

std::vector<std::string> splitWords(const std::string& s); // split(/\s+/).filter(Boolean)

} // namespace text
