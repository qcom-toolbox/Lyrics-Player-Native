#include "text.h"

#include "modules/skshaper/include/SkShaper.h"
#include "platform.h"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <unordered_map>

namespace {

sk_sp<SkFontMgr> g_mgr;
sk_sp<SkTypeface> g_faces[7];
std::unique_ptr<SkShaper> g_shaper;

struct CacheEntry {
    Shaped shaped;
    uint64_t lastUse = 0;
};
std::unordered_map<std::string, CacheEntry> g_cache;

// Optical size: like Chrome, set a variable font's 'opsz' axis to the font
// size, so large lyrics get the Display cut and panel text the Text cut.
struct OpszAxis {
    bool has = false;
    float min = 0, max = 0;
    std::vector<SkFontArguments::VariationPosition::Coordinate> base;
};
OpszAxis g_opsz[7];
std::unordered_map<int64_t, sk_sp<SkTypeface>> g_opszCache;
constexpr SkFourByteTag kOpsz = SkSetFourByteTag('o', 'p', 's', 'z');

void probeOpsz(int i) {
    OpszAxis& a = g_opsz[i];
    const sk_sp<SkTypeface>& tf = g_faces[i];
    int n = tf ? tf->getVariationDesignParameters({}) : 0;
    if (n <= 0) return;
    std::vector<SkFontParameters::Variation::Axis> axes(n);
    tf->getVariationDesignParameters({axes.data(), axes.size()});
    for (auto& ax : axes)
        if (ax.tag == kOpsz) { a.has = true; a.min = ax.min; a.max = ax.max; }
    if (!a.has) return;
    int m = tf->getVariationDesignPosition({});
    if (m > 0) {
        a.base.resize(m);
        tf->getVariationDesignPosition({a.base.data(), a.base.size()});
    }
}

sk_sp<SkTypeface> typefaceFor(int i, float size) {
    const OpszAxis& a = g_opsz[i];
    if (!a.has) return g_faces[i];
    float v = std::clamp(std::round(size * 4) / 4, a.min, a.max);
    int64_t key = (static_cast<int64_t>(i) << 32) | static_cast<int64_t>(v * 4);
    auto it = g_opszCache.find(key);
    if (it != g_opszCache.end()) return it->second;
    auto coords = a.base;
    bool set = false;
    for (auto& c : coords) if (c.axis == kOpsz) { c.value = v; set = true; }
    if (!set) coords.push_back({kOpsz, v});
    SkFontArguments args;
    args.setVariationDesignPosition({coords.data(), static_cast<int>(coords.size())});
    sk_sp<SkTypeface> clone = g_faces[i]->makeClone(args);
    if (!clone) clone = g_faces[i];
    g_opszCache[key] = clone;
    return clone;
}
uint64_t g_useCounter = 0;

class Collector final : public SkShaper::RunHandler {
public:
    struct Run {
        SkFont font;
        std::vector<SkGlyphID> glyphs;
        std::vector<SkPoint> positions;
        std::vector<uint32_t> clusters;
    };
    std::vector<Run> runs;
    float x = 0;

    void beginLine() override {}
    void runInfo(const RunInfo&) override {}
    void commitRunInfo() override {}
    Buffer runBuffer(const RunInfo& info) override {
        runs.push_back(Run{info.fFont, {}, {}, {}});
        Run& r = runs.back();
        r.glyphs.resize(info.glyphCount);
        r.positions.resize(info.glyphCount);
        r.clusters.resize(info.glyphCount);
        return Buffer{r.glyphs.data(), r.positions.data(), nullptr, r.clusters.data(), {x, 0}};
    }
    void commitRunBuffer(const RunInfo& info) override { x += info.fAdvance.fX; }
    void commitLine() override {}
};

std::string cacheKey(Face face, float size, const std::string& s, float ls) {
    char buf[64];
    snprintf(buf, sizeof buf, "%d|%.3f|%.3f|", static_cast<int>(face), size, ls);
    return buf + s;
}

// Number of code points before each UTF-8 byte offset.
std::vector<uint32_t> charIndexByByte(const std::string& s) {
    std::vector<uint32_t> idx(s.size() + 1);
    uint32_t c = 0;
    for (size_t i = 0; i < s.size(); i++) {
        idx[i] = c;
        if (i + 1 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80) c++;
    }
    idx[s.size()] = c;
    return idx;
}

uint32_t decodeUtf8(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    int extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if ((c >> 5) == 6) { cp = c & 0x1F; extra = 1; }
    else if ((c >> 4) == 14) { cp = c & 0x0F; extra = 2; }
    else if ((c >> 3) == 30) { cp = c & 0x07; extra = 3; }
    else { i++; return 0xFFFD; }
    i++;
    for (int k = 0; k < extra && i < s.size(); k++, i++) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
    return cp;
}

void encodeUtf8(uint32_t cp, std::string& out) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

} // namespace

namespace text {

void init() {
    g_mgr = platform::makeFontMgr();
    for (int i = 0; i < 7; i++) {
        g_faces[i] = platform::typeface(static_cast<Face>(i), g_mgr);
        probeOpsz(i);
    }
    if (getenv("PEARLYRICS_FONT_DEBUG"))
        for (int i = 0; i < 7; i++)
            SDL_Log("face %d opsz=%d [%g..%g] axes=%zu", i, g_opsz[i].has, g_opsz[i].min, g_opsz[i].max, g_opsz[i].base.size());
    g_shaper = SkShaper::Make(g_mgr);
    if (!g_shaper) g_shaper = SkShaper::MakePrimitive();
}

sk_sp<SkFontMgr> fontMgr() { return g_mgr; }

SkFont font(Face face, float size) {
    SkFont f(typefaceFor(static_cast<int>(face), size), size);
    f.setEdging(SkFont::Edging::kAntiAlias);
    f.setSubpixel(true);
    f.setHinting(SkFontHinting::kNone);
    f.setLinearMetrics(true);
    return f;
}

Metrics metrics(Face face, float size) {
    SkFontMetrics m;
    font(face, size).getMetrics(&m);
    return {-m.fAscent, m.fDescent};
}

float baselineInLineBox(Face face, float size, float lineHeight) {
    Metrics m = metrics(face, size);
    return (lineHeight - (m.ascent + m.descent)) / 2 + m.ascent;
}

const Shaped& shape(Face face, float size, const std::string& s, float ls) {
    std::string key = cacheKey(face, size, s, ls);
    auto it = g_cache.find(key);
    if (it != g_cache.end()) {
        it->second.lastUse = ++g_useCounter;
        return it->second.shaped;
    }
    if (g_cache.size() > 3000) {
        // Drop the least recently used half.
        std::vector<uint64_t> uses;
        uses.reserve(g_cache.size());
        for (auto& [k, e] : g_cache) uses.push_back(e.lastUse);
        std::nth_element(uses.begin(), uses.begin() + uses.size() / 2, uses.end());
        uint64_t cut = uses[uses.size() / 2];
        for (auto i = g_cache.begin(); i != g_cache.end();) i = i->second.lastUse <= cut ? g_cache.erase(i) : std::next(i);
    }

    Shaped out;
    if (!s.empty()) {
        Collector c;
        g_shaper->shape(s.data(), s.size(), font(face, size), true, 1e9f, &c);
        auto charIdx = charIndexByByte(s);
        SkTextBlobBuilder builder;
        for (auto& run : c.runs) {
            if (run.glyphs.empty()) continue;
            const auto& buf = builder.allocRunPos(run.font, static_cast<int>(run.glyphs.size()));
            for (size_t g = 0; g < run.glyphs.size(); g++) {
                buf.glyphs[g] = run.glyphs[g];
                uint32_t cl = std::min<uint32_t>(run.clusters[g], static_cast<uint32_t>(s.size()));
                float extra = ls * static_cast<float>(charIdx[cl]);
                buf.points()[g] = {run.positions[g].fX + extra, run.positions[g].fY};
            }
        }
        out.blob = builder.make();
        out.width = c.x + ls * static_cast<float>(charIdx[s.size()]);
    }
    auto& e = g_cache[key];
    e.shaped = std::move(out);
    e.lastUse = ++g_useCounter;
    return e.shaped;
}

void draw(SkCanvas* canvas, Face face, float size, const std::string& s, float x, float baseline,
          const SkPaint& paint, float ls) {
    const Shaped& sh = shape(face, size, s, ls);
    if (sh.blob) canvas->drawTextBlob(sh.blob, x, baseline, paint);
}

std::vector<std::string> splitWords(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : s) {
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v') {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur += ch;
        }
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

std::vector<std::string> wrap(Face face, float size, const std::string& s, float maxWidth, float ls, bool breakAll) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find('\n', start);
        std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (breakAll) {
            std::string line;
            size_t i = 0;
            while (i < para.size()) {
                size_t j = i;
                decodeUtf8(para, j);
                std::string next = line + para.substr(i, j - i);
                if (!line.empty() && width(face, size, next, ls) > maxWidth) {
                    lines.push_back(line);
                    line = para.substr(i, j - i);
                } else {
                    line = std::move(next);
                }
                i = j;
            }
            lines.push_back(line);
        } else {
            std::string line;
            for (auto& w : splitWords(para)) {
                std::string next = line.empty() ? w : line + " " + w;
                if (!line.empty() && width(face, size, next, ls) > maxWidth) {
                    lines.push_back(line);
                    line = w;
                } else {
                    line = std::move(next);
                }
            }
            lines.push_back(line);
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

std::string upper(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        uint32_t c = decodeUtf8(s, i);
        if (c >= 'a' && c <= 'z') c -= 32;
        else if (c == 0xDF) { out += "SS"; continue; }
        else if ((c >= 0xE0 && c <= 0xFE && c != 0xF7)) c -= 32;
        else if (c == 0xFF) c = 0x178;
        else if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149) {
            // Latin Extended-A: pairs, odd = lower (with a few ranges shifted by one).
            bool shifted = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
            if (shifted ? (c % 2 == 0) : (c % 2 == 1)) c -= 1;
        } else if (c == 0x131) c = 'I';
        else if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) c -= 32;            // Greek
        else if (c == 0x3C2) c = 0x3A3;
        else if (c >= 0x430 && c <= 0x44F) c -= 32;                          // Cyrillic
        else if (c >= 0x450 && c <= 0x45F) c -= 80;
        else if (c >= 0x1E00 && c <= 0x1EFF && (c % 2 == 1)) c -= 1;         // Latin Extended Additional (Vietnamese)
        encodeUtf8(c, out);
    }
    return out;
}

} // namespace text
