#include "stage.h"

#include "anim.h"
#include "app.h"
#include "text.h"

#include "include/core/SkBlurTypes.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImageFilter.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/effects/SkGradientShader.h"
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkRuntimeEffect.h"

#include <array>
#include <cmath>

namespace {

constexpr float REM = 16;
constexpr float LYRIC_FONT = 3.8f * REM;          // .lyric-line font-size
constexpr float LINE_HEIGHT = 1.35f;
constexpr double PI = 3.14159265358979323846;

// CSS blur radius → Skia sigma (drop-shadow and text-shadow use radius/2;
// filter: blur() takes the sigma directly).
inline float shadowSigma(float radius) { return radius / 2; }

SkColor withAlpha(SkColor c, float a) {
    return SkColorSetA(c, static_cast<U8CPU>(std::clamp(std::lround(a * 255), 0L, 255L)));
}

// -------------------------------------------------------------- color matrices

// CSS brightness(b) then saturate(s), as one color matrix.
sk_sp<SkColorFilter> brightnessSaturate(float b, float s) {
    // saturate() matrix (Filter Effects spec), applied after brightness.
    const float r0 = 0.213f + 0.787f * s, r1 = 0.715f - 0.715f * s, r2 = 0.072f - 0.072f * s;
    const float g0 = 0.213f - 0.213f * s, g1 = 0.715f + 0.285f * s, g2 = 0.072f - 0.072f * s;
    const float b0 = 0.213f - 0.213f * s, b1 = 0.715f - 0.715f * s, b2 = 0.072f + 0.928f * s;
    float m[20] = {r0 * b, r1 * b, r2 * b, 0, 0, g0 * b, g1 * b, g2 * b, 0, 0,
                   b0 * b, b1 * b, b2 * b, 0, 0, 0,      0,      0,      1, 0};
    return SkColorFilters::Matrix(m);
}

sk_sp<SkColorFilter> brightness(float b) {
    float m[20] = {b, 0, 0, 0, 0, 0, b, 0, 0, 0, 0, 0, b, 0, 0, 0, 0, 0, 1, 0};
    return SkColorFilters::Matrix(m);
}

// ---------------------------------------------------- gradient text shader
// A CSS linear-gradient as an element background: one tile of tileW x tileH
// holding the angled gradient, repeated, shifted by background-position.
const char* kGradientSkSL = R"(
uniform float2 uTile;
uniform float uOffset;
uniform float2 uDir;
uniform float uLen;
uniform float uCount;
uniform half4 uC0; uniform half4 uC1; uniform half4 uC2; uniform half4 uC3; uniform half4 uC4;
uniform float4 uS; uniform float uS4;

half4 seg(half4 a, half4 b, float t, float s0, float s1) {
    return mix(a, b, half(clamp((t - s0) / max(s1 - s0, 1e-5), 0.0, 1.0)));
}

half4 main(float2 p) {
    float x = p.x - uOffset;
    x = x - uTile.x * floor(x / uTile.x);
    float y = p.y - uTile.y * floor(p.y / uTile.y);
    float t = dot(float2(x, y) - uTile * 0.5, uDir) / uLen + 0.5;
    t = clamp(t, 0.0, 1.0);
    if (t <= uS.x) return uC0;
    if (t <= uS.y || uCount < 2.5) return seg(uC0, uC1, t, uS.x, uS.y);
    if (t <= uS.z || uCount < 3.5) return seg(uC1, uC2, t, uS.y, uS.z);
    if (t <= uS.w || uCount < 4.5) return seg(uC2, uC3, t, uS.z, uS.w);
    return seg(uC3, uC4, t, uS.w, uS4);
}
)";

sk_sp<SkRuntimeEffect> gradientEffect() {
    static sk_sp<SkRuntimeEffect> effect = [] {
        auto [e, err] = SkRuntimeEffect::MakeForShader(SkString(kGradientSkSL));
        if (!e) SkDebugf("gradient shader: %s\n", err.c_str());
        return e;
    }();
    return effect;
}

struct GradientSpec {
    float angleDeg;
    float sizeMul;  // background-size: N% auto
    int count;
    SkColor colors[5];
    float stops[5];
};

sk_sp<SkShader> makeGradient(const GradientSpec& g, float boxW, float boxH, float positionPct) {
    auto effect = gradientEffect();
    if (!effect) return nullptr;
    float tileW = boxW * g.sizeMul;
    float tileH = boxH;
    double a = g.angleDeg * PI / 180;
    float dx = static_cast<float>(std::sin(a)), dy = static_cast<float>(-std::cos(a));
    float len = std::fabs(tileW * dx) + std::fabs(tileH * dy);
    float offset = (boxW - tileW) * positionPct; // background-position-x: P
    SkRuntimeShaderBuilder b(effect);
    b.uniform("uTile") = SkV2{tileW, tileH};
    b.uniform("uOffset") = offset;
    b.uniform("uDir") = SkV2{dx, dy};
    b.uniform("uLen") = std::max(len, 1e-3f);
    b.uniform("uCount") = static_cast<float>(g.count);
    const char* names[5] = {"uC0", "uC1", "uC2", "uC3", "uC4"};
    for (int i = 0; i < 5; i++) {
        SkColor c = g.colors[std::min(i, g.count - 1)];
        b.uniform(names[i]) = SkV4{SkColorGetR(c) / 255.f, SkColorGetG(c) / 255.f, SkColorGetB(c) / 255.f, 1.f};
    }
    b.uniform("uS") = SkV4{g.stops[0], g.stops[1], g.count > 2 ? g.stops[2] : 1.f, g.count > 3 ? g.stops[3] : 1.f};
    b.uniform("uS4") = g.count > 4 ? g.stops[4] : 1.f;
    return b.makeShader();
}

// ----------------------------------------------------------- word drawing

enum class WordStyle { Melancholic, Vivid, MelRevealed, VividRevealed };

struct WordTransform {
    float opacity = 1, tx = 0, ty = 0, scale = 1, rot = 0, blur = 0;
};

// wordBurst / wordBurstVivid at progress p (0..1).
WordTransform burst(double p, bool vivid, const SceneWord& w) {
    WordTransform t;
    if (p < 0) p = 0;
    if (!vivid) {
        static const CubicBezier e(0.19, 0.75, 0.22, 1);
        const double off[4] = {0, 0.45, 0.7, 1};
        const double tx[4] = {w.drift, -0.4 * w.drift, 0.15 * w.drift, 0};
        const double ty[4] = {64, -12, 4, 0};
        const double sc[4] = {0.85, 1.1, 0.96, 1};
        const double rt[4] = {w.tilt, -0.6 * w.tilt, 0.25 * w.tilt, w.restTilt};
        const double bl[4] = {15, 1, 0, 0};
        const double offO[3] = {0, 0.45, 1};
        const double op[3] = {0, 1, 1};
        t.tx = static_cast<float>(keyframes(p, off, tx, e));
        t.ty = static_cast<float>(keyframes(p, off, ty, e));
        t.scale = static_cast<float>(keyframes(p, off, sc, e));
        t.rot = static_cast<float>(keyframes(p, off, rt, e));
        t.blur = static_cast<float>(keyframes(p, off, bl, e));
        t.opacity = static_cast<float>(keyframes(p, offO, op, e));
    } else {
        static const CubicBezier e(0.34, 1.9, 0.5, 1);
        const double off[4] = {0, 0.6, 0.8, 1};
        const double ty[4] = {60, -14, 4, 0};
        const double sc[4] = {0.7, 1.18, 0.96, 1};
        const double rt[4] = {-6, 2, -1, 0};
        const double offB[3] = {0, 0.6, 1};
        const double bl[3] = {18, 0, 0};
        const double op[3] = {0, 1, 1};
        t.tx = 0;
        t.ty = static_cast<float>(keyframes(p, off, ty, e));
        t.scale = static_cast<float>(keyframes(p, off, sc, e));
        t.rot = static_cast<float>(keyframes(p, off, rt, e));
        t.blur = static_cast<float>(keyframes(p, offB, bl, e));
        t.opacity = static_cast<float>(keyframes(p, offB, op, e));
    }
    t.opacity = std::clamp(t.opacity, 0.f, 1.f);
    t.blur = std::max(0.f, t.blur);
    return t;
}

struct WordDrawCtx {
    const App& app;
    double now;
    float font;
};

GradientSpec specFor(WordStyle style, const App& app) {
    const Palette& p = app.palette;
    bool album = app.paletteFromAlbum;
    switch (style) {
        case WordStyle::Melancholic:
            return {160, 2.8f, 4, {p.m1, p.m2, p.m3, p.m4, p.m4}, {0, 0.32f, 0.6f, 1, 1}};
        case WordStyle::MelRevealed:
            return {160, 2.f, 3, {p.m1, album ? p.m2 : SkColorSetRGB(0xA8, 0x93, 0xC4), p.m1, p.m1, p.m1}, {0, 0.5f, 1, 1, 1}};
        case WordStyle::Vivid:
            return {120, 3.f, 5, {p.v1, p.v2, p.v1, p.v3, p.v1}, {0, 0.25f, 0.5f, 0.75f, 1}};
        case WordStyle::VividRevealed:
            return {120, 2.f, 3, {p.v1, p.v4, p.v1, p.v1, p.v1}, {0, 0.45f, 0.9f, 1, 1}};
    }
    return {};
}

// Draws one .lyric-word: box (w x h) with its top-left at the origin of the
// current transform.
void drawWordBox(SkCanvas* c, const App& app, const std::string& word, float font, float boxW, float boxH,
                 WordStyle style, float positionPct, float opacity, float blur) {
    if (opacity <= 0.002f) return;
    float ls = -0.04f * font;
    float baseline = text::baselineInLineBox(Face::Black, font, boxH);
    bool mel = style == WordStyle::Melancholic || style == WordStyle::MelRevealed;

    bool layer = opacity < 0.999f || blur > 0.05f;
    if (layer) {
        SkPaint lp;
        lp.setAlphaf(opacity);
        if (blur > 0.05f) lp.setImageFilter(SkImageFilters::Blur(blur, blur, SkTileMode::kDecal, nullptr));
        float pad = 3 * blur + (mel ? 110 : 0);
        SkRect bounds = SkRect::MakeLTRB(-pad - font, -pad - font, boxW + pad + font, boxH + pad + font);
        c->saveLayer(&bounds, &lp);
    }

    if (mel) {
        // text-shadow: 0 0 44px glow / .55, 0 8px 60px black / .6. With
        // background-clip: text Chrome paints the shadows under the gradient
        // fill (checked against Electron); the first shadow is on top.
        SkColor glow = app.palette.mGlow;
        SkPaint sh;
        sh.setAntiAlias(true);
        sh.setColor(SkColorSetARGB(153, 0, 0, 0));
        sh.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, shadowSigma(60)));
        text::draw(c, Face::Black, font, word, 0, baseline + 8, sh, ls);
        sh.setColor(withAlpha(glow, 0.55f));
        sh.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, shadowSigma(44)));
        text::draw(c, Face::Black, font, word, 0, baseline, sh, ls);
    }
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setShader(makeGradient(specFor(style, app), boxW, boxH, positionPct));
    text::draw(c, Face::Black, font, word, 0, baseline, fill, ls);
    if (layer) c->restore();
}

// wordShine: background-position 0% → N%, ease-in-out, infinite alternate.
float shinePosition(double now, const SceneWord& w, bool vivid) {
    // wordShine 1.8s / wordShineVivid 1.6s. (Electron forced 1.8s on both.)
    double p = progressInfinite(now, w.start, vivid ? 1600 : w.shineMs, true);
    if (p < 0) p = 0;
    return static_cast<float>(ease::EaseInOut(p) * (vivid ? 3.0 : 2.8));
}

// ------------------------------------------------------------- line layout

struct Box {
    float x, y, w, h;
};

// .lyric-line: flex, wrap, centered, gap 0.35em 0.5em.
std::vector<Box> layoutWords(const std::vector<float>& widths, const std::vector<float>& heights, float lineFont,
                             float containerX, float containerW, float centerY, float& totalH) {
    float gapX = 0.5f * lineFont, gapY = 0.35f * lineFont;
    std::vector<std::vector<size_t>> rows;
    float rowW = 0;
    for (size_t i = 0; i < widths.size(); i++) {
        if (rows.empty() || (rowW + gapX + widths[i] > containerW + 0.01f && !rows.back().empty())) {
            rows.push_back({});
            rowW = widths[i];
        } else {
            rowW += gapX + widths[i];
        }
        rows.back().push_back(i);
    }
    std::vector<float> rowH(rows.size(), 0);
    totalH = 0;
    for (size_t r = 0; r < rows.size(); r++) {
        for (size_t i : rows[r]) rowH[r] = std::max(rowH[r], heights[i]);
        totalH += rowH[r] + (r ? gapY : 0);
    }
    std::vector<Box> boxes(widths.size());
    float y = centerY - totalH / 2;
    for (size_t r = 0; r < rows.size(); r++) {
        float w = 0;
        for (size_t k = 0; k < rows[r].size(); k++) w += widths[rows[r][k]] + (k ? gapX : 0);
        float x = containerX + (containerW - w) / 2;
        for (size_t i : rows[r]) {
            boxes[i] = {x, y, widths[i], rowH[r]}; // align-items: stretch
            x += widths[i] + gapX;
        }
        y += rowH[r] + gapY;
    }
    return boxes;
}

// ---------------------------------------------------------------- the line

void drawLine(SkCanvas* c, const App& app, const SceneLine& line, double now, float W, float H) {
    const bool vivid = app.vivid();
    float containerW = app.containerWidth();
    float containerX = (W - containerW) / 2;
    float centerY = H / 2;

    // Wrapper animations: glow (lineGlow), iconBreathe, pulse, fade out.
    float wrapOpacity = 1, wrapScale = 1, wrapTy = 0, wrapBlur = 0;
    float glowP = 0;
    // The glow is kept through the End Early fade (Electron's lineFadeOut
    // dropped it at once, so the halo popped off before the text faded).
    if (line.live) {
        double glowEnd = line.out ? std::min(now, line.outStart) : now;
        glowP = static_cast<float>(ease::EaseOut(std::max(0.0, progressOnce(glowEnd, line.start, line.glowMs))));
    }
    if (line.out) {
        double p = progressOnce(now, line.outStart, 400);
        double e = ease::Ease(std::max(0.0, p));
        wrapOpacity = static_cast<float>(1 - e);
        wrapTy = static_cast<float>(-12 * e);
        wrapBlur = static_cast<float>(8 * e);
        if (wrapOpacity <= 0) return;
    } else {
        if (line.icon) {
            // iconBreathe: 2.4s, starting once the glow has come in (Electron's
            // inline duration also sped the breathing up to the glow's 900ms).
            double p = progressInfinite(now, line.start, 2400, false, line.glowMs);
            if (p >= 0) {
                const double off[3] = {0, 0.5, 1};
                const double sc[3] = {1, 1.12, 1};
                const double op[3] = {1, 0.75, 1};
                wrapScale = static_cast<float>(keyframes(p, off, sc, ease::EaseInOut));
                wrapOpacity = static_cast<float>(keyframes(p, off, op, ease::EaseInOut));
            }
        }
        if (line.pulse) {
            double p = progressInfinite(now, line.start, 2600, false);
            const double off[3] = {0, 0.5, 1};
            const double op[3] = {0.2, 0.5, 0.2};
            const double sc[3] = {0.98, 1.01, 0.98};
            wrapOpacity = static_cast<float>(keyframes(p, off, op, ease::EaseInOut));
            wrapScale = static_cast<float>(keyframes(p, off, sc, ease::EaseInOut));
        } else if (line.isMessage) {
            wrapOpacity = line.messageOpacity;
        }
    }

    // ---- layout
    std::vector<float> widths, heights, fonts;
    float lineFont = line.isMessage ? line.messageFontPx : LYRIC_FONT;
    std::vector<std::string> messageLines;
    float totalH = 0;
    std::vector<Box> boxes;
    if (line.isMessage) {
        messageLines = text::wrap(Face::Black, lineFont, line.message, containerW, -0.04f * lineFont);
        totalH = static_cast<float>(messageLines.size()) * lineFont * LINE_HEIGHT;
    } else {
        for (auto& w : line.words) {
            float f = line.icon ? LYRIC_FONT * 1.5f : LYRIC_FONT;
            fonts.push_back(f);
            widths.push_back(text::width(Face::Black, f, w.text, -0.04f * f));
            heights.push_back(f * LINE_HEIGHT);
        }
        boxes = layoutWords(widths, heights, LYRIC_FONT, containerX, containerW, centerY, totalH);
    }
    SkRect wrapRect = SkRect::MakeXYWH(containerX, centerY - totalH / 2, containerW, totalH);

    c->save();
    // Wrapper transform about its center.
    c->translate(0, wrapTy);
    if (wrapScale != 1) {
        c->translate(wrapRect.centerX(), wrapRect.centerY());
        c->scale(wrapScale, wrapScale);
        c->translate(-wrapRect.centerX(), -wrapRect.centerY());
    }

    // Wrapper filter: glow drop-shadows, or the fade's blur, plus opacity.
    sk_sp<SkImageFilter> filter;
    if (glowP > 0.001f) {
        if (!vivid) {
            SkColor g1 = app.paletteFromAlbum ? app.palette.mGlow : SkColorSetRGB(120, 85, 165);
            SkColor g2 = app.palette.mGlowDeep;
            float s1 = shadowSigma(60 * glowP), s2 = shadowSigma(130 * glowP);
            auto first = SkImageFilters::DropShadow(0, 0, s1, s1, withAlpha(g1, 0.6f * glowP), nullptr);
            filter = SkImageFilters::DropShadow(0, 0, s2, s2, withAlpha(g2, 0.45f * glowP), first);
        } else {
            float s = shadowSigma(45 * glowP);
            filter = SkImageFilters::DropShadow(0, 0, s, s, withAlpha(app.palette.vGlow, 0.55f * glowP), nullptr);
        }
    }
    if (wrapBlur > 0.05f) {
        auto blur = SkImageFilters::Blur(wrapBlur, wrapBlur, SkTileMode::kDecal, nullptr);
        filter = filter ? SkImageFilters::Compose(filter, blur) : blur;
    }
    bool layer = filter || wrapOpacity < 0.999f;
    if (layer) {
        SkPaint lp;
        lp.setAlphaf(std::clamp(wrapOpacity, 0.f, 1.f));
        lp.setImageFilter(filter);
        c->saveLayer(nullptr, &lp);
    }

    if (line.isMessage) {
        SkPaint p;
        p.setAntiAlias(true);
        p.setColor(SK_ColorWHITE);
        float lh = lineFont * LINE_HEIGHT;
        float baseline = text::baselineInLineBox(Face::Black, lineFont, lh);
        float y = wrapRect.top();
        for (auto& ml : messageLines) {
            float w = text::width(Face::Black, lineFont, ml, -0.04f * lineFont);
            text::draw(c, Face::Black, lineFont, ml, wrapRect.centerX() - w / 2, y + baseline, p, -0.04f * lineFont);
            y += lh;
        }
    } else {
        for (size_t i = 0; i < line.words.size(); i++) {
            const SceneWord& w = line.words[i];
            const Box& b = boxes[i];
            WordTransform t;
            WordStyle style;
            float pos = 0;
            if (w.revealed) {
                style = vivid ? WordStyle::VividRevealed : WordStyle::MelRevealed;
                t.opacity = vivid ? 0.45f : 0.3f;
                t.rot = vivid ? 0 : w.restTilt;
            } else {
                style = vivid ? WordStyle::Vivid : WordStyle::Melancholic;
                t = burst(progressOnce(now, w.start, w.burstMs), vivid, w);
                pos = shinePosition(now, w, vivid);
            }
            c->save();
            c->translate(b.x + b.w / 2 + t.tx, b.y + b.h / 2 + t.ty);
            if (t.rot) c->rotate(t.rot);
            if (t.scale != 1) c->scale(t.scale, t.scale);
            c->translate(-b.w / 2, -b.h / 2);
            drawWordBox(c, app, w.text, fonts[i], b.w, b.h, style, pos, t.opacity, t.blur);
            c->restore();
        }
    }
    if (layer) c->restore();
    c->restore();
}

// ------------------------------------------------------ Instagram block

void drawKb(SkCanvas* c, const App& app, const KbStage& stage, double now, float W, float H) {
    const bool vivid = app.vivid();
    float containerW = app.containerWidth();
    float stageX = (W - containerW) / 2;
    float stageY = H / 2 - stage.height / 2;
    float cx = stageX + containerW / 2, cy = stageY + stage.height / 2;

    float stOpacity = 1, stTy = 0, stBlur = 0;
    if (stage.out) {
        double e = ease::Ease(std::max(0.0, progressOnce(now, stage.outStart, 400)));
        stOpacity = static_cast<float>(1 - e);
        stTy = static_cast<float>(-12 * e);
        stBlur = static_cast<float>(8 * e);
        if (stOpacity <= 0) return;
    }
    c->save();
    c->translate(0, stTy);
    bool stLayer = stage.out;
    if (stLayer) {
        SkPaint lp;
        lp.setAlphaf(stOpacity);
        if (stBlur > 0.05f) lp.setImageFilter(SkImageFilters::Blur(stBlur, stBlur, SkTileMode::kDecal, nullptr));
        c->saveLayer(nullptr, &lp);
    }

    SkColor rowColor = vivid ? app.palette.v1 : app.palette.m1;
    SkColor colColor = vivid ? app.palette.v2 : app.palette.m2;
    SkColor glow = vivid ? app.palette.vGlow : app.palette.mGlow;
    float glowAlpha = vivid ? 0.5f : 0.45f;
    static const CubicBezier inEase(0.22, 1, 0.36, 1);
    static const CubicBezier outEase(0.55, 0, 0.75, 0.3);
    static const CubicBezier popEase(0.34, 1.56, 0.64, 1);

    for (const KbBlock& b : stage.blocks) {
        // Block transform: kbIn from (in), or kbOut to (out).
        float op = 1, tx = 0, ty = 0, rot = 0, sc = 1;
        if (b.out) {
            double e = outEase(std::max(0.0, progressOnce(now, b.outStart, 500)));
            op = static_cast<float>(1 - e);
            tx = static_cast<float>(b.outX * e);
            ty = static_cast<float>(b.outY * e);
            rot = static_cast<float>(b.outRot * e);
            sc = static_cast<float>(1 - 0.15 * e);
        } else {
            double e = inEase(std::max(0.0, progressOnce(now, b.start, 550)));
            op = static_cast<float>(e);
            tx = static_cast<float>(b.inX * (1 - e));
            ty = static_cast<float>(b.inY * (1 - e));
            rot = static_cast<float>(b.inRot * (1 - e));
            sc = static_cast<float>(0.85 + 0.15 * e);
        }
        op = std::clamp(op, 0.f, 1.f);
        if (op <= 0.002f) continue;

        // Inner layout: [col][gap][stack] or [stack][gap][col].
        float lh = 0.92f;
        std::vector<float> rowW;
        float stackW = 0;
        for (auto& r : b.rows) {
            std::string s;
            for (size_t k = 0; k < r.spans.size(); k++) s += (k ? " " : "") + b.spans[static_cast<size_t>(r.spans[k])].text;
            float w = text::width(Face::Black, r.font, s, -0.02f * r.font);
            rowW.push_back(w);
            stackW = std::max(stackW, w);
        }
        float colW = b.hasCol ? b.colFont * lh : 0;
        float innerW = stackW + (b.hasCol ? b.gap + colW : 0);
        float innerH = b.stackH;
        float innerScale = b.stackH > b.size ? b.size / b.stackH : 1;

        c->save();
        c->translate(cx + tx, cy + ty);
        if (rot) c->rotate(rot);
        if (sc != 1) c->scale(sc, sc);
        SkPaint lp;
        lp.setAlphaf(op);
        float s = shadowSigma(40);
        lp.setImageFilter(SkImageFilters::DropShadow(0, 0, s, s, withAlpha(glow, glowAlpha), nullptr));
        c->saveLayer(nullptr, &lp);
        if (innerScale != 1) c->scale(innerScale, innerScale);
        float left = -innerW / 2, top = -innerH / 2;
        float stackX = b.hasCol && b.colLeft ? left + colW + b.gap : left;
        float colX = b.colLeft ? left : left + stackW + b.gap;

        auto drawRowWords = [&](const KbRowLayout& r, float x0, float rowTop, SkColor color) {
            float font = r.font;
            float ls = -0.02f * font;
            float boxH = font * lh;
            float baseline = text::baselineInLineBox(Face::Black, font, boxH);
            std::string prefix;
            for (size_t k = 0; k < r.spans.size(); k++) {
                const KbSpan& sp = b.spans[static_cast<size_t>(r.spans[k])];
                float x = x0 + (k ? text::width(Face::Black, font, prefix + " ", ls) : 0);
                prefix += (k ? " " : "") + sp.text;
                float ww = text::width(Face::Black, font, sp.text, ls);
                // .kb-word: opacity 0, scale .6, blur 6 → kbPop.
                float wo = 0, wsc = 0.6f, wb = 6;
                if (sp.on) {
                    double e = popEase(std::max(0.0, progressOnce(now, sp.onStart, 320)));
                    wo = static_cast<float>(std::clamp(e, 0.0, 1.0));
                    wsc = static_cast<float>(0.6 + 0.4 * e);
                    wb = static_cast<float>(std::max(0.0, 6 * (1 - e)));
                }
                if (wo <= 0.002f) continue;
                c->save();
                c->translate(x + ww / 2, rowTop + boxH / 2);
                c->scale(wsc, wsc);
                SkPaint wp;
                wp.setAlphaf(wo);
                if (wb > 0.05f) wp.setImageFilter(SkImageFilters::Blur(wb, wb, SkTileMode::kDecal, nullptr));
                bool layer = wo < 0.999f || wb > 0.05f;
                if (layer) c->saveLayer(nullptr, &wp);
                SkPaint p;
                p.setAntiAlias(true);
                p.setColor(color);
                text::draw(c, Face::Black, font, sp.text, -ww / 2, -boxH / 2 + baseline, p, ls);
                if (layer) c->restore();
                c->restore();
            }
        };

        float y = top;
        for (size_t i = 0; i < b.rows.size(); i++) {
            float x0 = stackX + (stackW - rowW[i]) / 2;
            drawRowWords(b.rows[i], x0, y, rowColor);
            y += b.rows[i].font * lh;
        }
        if (b.hasCol) {
            // writing-mode: vertical-rl (glyphs turned 90° clockwise), centered
            // along the stack's height; the left column is turned 180° more.
            std::string s;
            for (size_t k = 0; k < b.col.spans.size(); k++) s += (k ? " " : "") + b.spans[static_cast<size_t>(b.col.spans[k])].text;
            float len = text::width(Face::Black, b.col.font, s, -0.02f * b.col.font);
            c->save();
            c->translate(colX + colW / 2, top + innerH / 2);
            c->rotate(b.colLeft ? -90 : 90);
            drawRowWords(b.col, -len / 2, -colW / 2, colColor);
            c->restore();
        }
        c->restore(); // layer
        c->restore();
    }
    if (stLayer) c->restore();
    c->restore();
}

// ------------------------------------------------------------- background

void drawBackground(SkCanvas* c, App& app, double now, float W, float H, float kick, float bass) {
    c->clear(SkColorSetRGB(6, 6, 10)); // body background

    // .bg-pulse (vivid only): bgBeatPulse on the image, overlayPulse on the vignette.
    bool pulsing = app.vivid() && app.bgPulseClass && now - app.bgPulseStart < 700;
    double pulseP = pulsing ? (now - app.bgPulseStart) / 700 : -1;
    float blurR = 24, bright = 0.35f, sat = 1, pulseScale = 1;
    float overlayOpacity = 1;
    if (pulsing) {
        static const CubicBezier pe(0.22, 1, 0.36, 1);
        const double off[3] = {0, 0.22, 1};
        const double bl[3] = {24, 24 * 0.55, 24};
        const double br[3] = {0.35, 0.65, 0.35};
        const double sa[3] = {1, 1.45, 1};
        const double sc[3] = {1, 1.06, 1};
        const double ov[3] = {1, 0.72, 1};
        blurR = static_cast<float>(keyframes(pulseP, off, bl, pe));
        bright = static_cast<float>(keyframes(pulseP, off, br, pe));
        sat = static_cast<float>(keyframes(pulseP, off, sa, pe));
        pulseScale = static_cast<float>(keyframes(pulseP, off, sc, pe));
        overlayOpacity = static_cast<float>(keyframes(pulseP, off, ov, ease::Ease));
    } else if (app.uptempo) {
        overlayOpacity = 1 - kick * 0.3f;
    }

    if (app.bgImage) {
        // #bg-stage: inset -30px, bgDrift 22s ease-in-out infinite alternate.
        float sw = W + 60, sh = H + 60;
        double p = progressInfinite(now, 0, 22000, true);
        const double off[3] = {0, 0.5, 1};
        const double s[3] = {1.08, 1.18, 1.08};
        const double tx[3] = {0, -0.022, 0.022};
        const double ty[3] = {0, 0.016, -0.016};
        const double r[3] = {0, 0.7, -0.7};
        float ds = static_cast<float>(keyframes(p, off, s, ease::EaseInOut));
        float dtx = static_cast<float>(keyframes(p, off, tx, ease::EaseInOut)) * sw;
        float dty = static_cast<float>(keyframes(p, off, ty, ease::EaseInOut)) * sh;
        float dr = static_cast<float>(keyframes(p, off, r, ease::EaseInOut));

        c->save();
        // transform: scale() translate3d() rotate(), origin at the stage center.
        c->translate(W / 2, H / 2);
        c->scale(ds, ds);
        c->translate(dtx, dty);
        c->rotate(dr);
        // Uptempo: #bg-stage filter brightness/saturate on everything below.
        SkPaint stagePaint;
        bool stageLayer = app.uptempo && kick > 0.0005f;
        if (stageLayer) {
            stagePaint.setColorFilter(brightnessSaturate(1 + kick * 0.75f, 1 + kick * 0.5f));
            c->saveLayer(nullptr, &stagePaint);
        }
        // #bg-image: its own scale (pulse + Uptempo) around the center.
        float imgScale = pulseScale * (app.uptempo ? 1 + kick * 0.07f + bass * 0.03f : 1);
        c->scale(imgScale, imgScale);

        SkPaint layerPaint;
        layerPaint.setImageFilter(SkImageFilters::ColorFilter(
            brightnessSaturate(bright, sat), SkImageFilters::Blur(blurR, blurR, SkTileMode::kDecal, nullptr)));
        SkRect stageRect = SkRect::MakeXYWH(-sw / 2, -sh / 2, sw, sh);
        c->saveLayer(nullptr, &layerPaint);
        auto drawCover = [&](const sk_sp<SkImage>& img, float alpha) {
            float iw = static_cast<float>(img->width()), ih = static_cast<float>(img->height());
            float cover = std::max(sw / iw, sh / ih);
            float dw = iw * cover, dh = ih * cover;
            SkPaint ip;
            ip.setAlphaf(alpha);
            c->save();
            c->clipRect(stageRect);
            c->drawImageRect(img, SkRect::MakeXYWH(-dw / 2, -dh / 2, dw, dh),
                             SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), &ip);
            c->restore();
        };
        static const CubicBezier fadeEase(0.25, 1, 0.5, 1);
        double fp = progressOnce(now, app.bgFadeStart, 1000);
        if (app.bgPrevImage && fp < 1) {
            drawCover(app.bgPrevImage, 1);
            drawCover(app.bgImage, static_cast<float>(fadeEase(std::max(0.0, fp))));
        } else {
            drawCover(app.bgImage, 1);
            if (fp >= 1) app.bgPrevImage.reset();
        }
        c->restore();
        if (stageLayer) c->restore();
        c->restore();
    }

    // #bg-overlay: radial vignette.
    SkPaint ov;
    SkColor colors[3] = {SkColorSetARGB(0, 6, 6, 10), SkColorSetARGB(0, 6, 6, 10), SkColorSetARGB(230, 6, 6, 10)};
    float pos[3] = {0, 0.2f, 1};
    float radius = std::hypot(W / 2, H / 2);
    // CSS gradients interpolate in premultiplied space.
    ov.setShader(SkGradientShader::MakeRadial({W / 2, H / 2}, radius, colors, pos, 3, SkTileMode::kClamp,
                                              SkGradientShader::kInterpolateColorsInPremul_Flag, nullptr));
    ov.setAlphaf(std::clamp(overlayOpacity, 0.f, 1.f));
    c->drawRect(SkRect::MakeWH(W, H), ov);
}

// ---------------------------------------------------------------- cava

void drawCava(SkCanvas* c, App& app, double now, float W, float H) {
    // Canvas opacity 0 → 1 over 0.5s when Uptempo turns on.
    double fp = progressOnce(now, app.uptempoChangedAt, 500);
    float canvasOpacity = static_cast<float>(ease::Ease(std::max(0.0, fp)));
    if (canvasOpacity <= 0.002f) return;
    float h = H * 0.45f;
    float top = H - h;
    const Palette& pal = app.palette;
    SkColor topC = app.vivid() ? pal.cavaVivTop : pal.cavaMelTop;
    SkColor botC = app.vivid() ? pal.cavaVivBottom : pal.cavaMelBottom;
    float kick = app.audio.kick;
    float alpha = 0.5f + kick * 0.35f;

    constexpr int perSide = Audio::CAVA_BARS_PER_SIDE;
    constexpr int total = perSide * 2;
    float gap = std::max(2.f, W / total * 0.28f);
    float barW = (W - gap * (total - 1)) / total;
    float radius = std::min(barW / 2, 6.f);
    float mid = W / 2;
    SkPathBuilder path;
    SkVector radii[4] = {{radius, radius}, {radius, radius}, {0, 0}, {0, 0}};
    for (int i = 0; i < perSide; i++) {
        float barH = std::max(2.f, std::pow(app.audio.cavaLevels[static_cast<size_t>(i)], 1.3f) * h * 0.92f);
        float offset = gap / 2 + i * (barW + gap);
        SkRRect rr;
        rr.setRectRadii(SkRect::MakeXYWH(mid + offset, H - barH, barW, barH), radii);
        path.addRRect(rr);
        rr.setRectRadii(SkRect::MakeXYWH(mid - offset - barW, H - barH, barW, barH), radii);
        path.addRRect(rr);
    }
    SkPaint p;
    p.setAntiAlias(true);
    SkPoint pts[2] = {{0, H}, {0, top}};
    SkColor cols[2] = {withAlpha(botC, alpha * 0.25f), withAlpha(topC, alpha)};
    p.setShader(SkGradientShader::MakeLinear(pts, cols, nullptr, 2, SkTileMode::kClamp));
    // Canvas: filter brightness(1 + kick * .5), opacity transition.
    SkPaint lp;
    lp.setAlphaf(canvasOpacity);
    lp.setColorFilter(brightness(1 + kick * 0.5f));
    c->saveLayer(nullptr, &lp);
    c->drawPath(path.detach(), p);
    c->restore();
}

} // namespace

void drawStage(SkCanvas* c, App& app, double now, float W, float H) {
    bool up = app.uptempo;
    float kick = up ? app.audio.kick : 0, snare = up ? app.audio.snare : 0, bass = up ? app.audio.bass : 0;
    drawBackground(c, app, now, W, H, kick, bass);
    if (up) drawCava(c, app, now, W, H);

    c->save();
    if (up) {
        // .lyrics-container: translate, rotate, scale about its center.
        float dir = static_cast<float>(app.audio.shakeDir);
        c->translate(W / 2, H / 2);
        c->translate(snare * dir * 7, kick * -10);
        c->rotate(snare * dir * 1.4f);
        float s = 1 + kick * 0.09f;
        c->scale(s, s);
        c->translate(-W / 2, -H / 2);
    }
    if (app.scene.kind == Scene::Line) drawLine(c, app, app.scene.line, now, W, H);
    else if (app.scene.kind == Scene::Kb) drawKb(c, app, app.scene.kb, now, W, H);
    c->restore();
}
