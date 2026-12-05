#include "art.h"

#include "core.h"
#include "net.h"
#include "settings.h"

#include "include/codec/SkBmpDecoder.h"
#include "include/codec/SkCodec.h"
#include "include/codec/SkGifDecoder.h"
#include "include/codec/SkIcoDecoder.h"
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPngDecoder.h"
#include "include/codec/SkWbmpDecoder.h"
#include "include/codec/SkWebpDecoder.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkData.h"
#include "include/core/SkSurface.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

// ------------------------------------------------------------ palette

static SkColor hslToRgb(float h, float s, float l) {
    h = std::fmod(std::fmod(h, 360.f) + 360.f, 360.f);
    s = std::clamp(s, 0.f, 1.f);
    l = std::clamp(l, 0.f, 1.f);
    float c = (1 - std::fabs(2 * l - 1)) * s;
    float x = c * (1 - std::fabs(std::fmod(h / 60.f, 2.f) - 1));
    float m = l - c / 2;
    float r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }
    // JS Math.round: halves round up.
    auto q = [](float v) { return static_cast<U8CPU>(std::clamp(std::floor((v) * 255 + 0.5f), 0.f, 255.f)); };
    return SkColorSetRGB(q(r + m), q(g + m), q(b + m));
}

static void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
    r /= 255; g /= 255; b /= 255;
    float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    l = (mx + mn) / 2;
    float d = mx - mn;
    h = 0;
    s = 0;
    if (d != 0) {
        s = d / (1 - std::fabs(2 * l - 1));
        if (mx == r) h = 60 * std::fmod((g - b) / d, 6.f);
        else if (mx == g) h = 60 * ((b - r) / d + 2);
        else h = 60 * ((r - g) / d + 4);
    }
    if (h < 0) h += 360;
}

static float clampSat(float s, float lo, float hi) { return std::min(hi, std::max(lo, s)); }

Palette Palette::defaults() {
    Palette p;
    p.m1 = SkColorSetRGB(0xF7, 0xF1, 0xFB);
    p.m2 = SkColorSetRGB(0xB3, 0x9C, 0xD0);
    p.m3 = SkColorSetRGB(0x4D, 0x3B, 0x6E);
    p.m4 = SkColorSetRGB(0xCE, 0xB9, 0xE3);
    // CSS fallbacks differ per use; these are the var() defaults in style.css.
    p.mGlow = SkColorSetRGB(160, 120, 210);
    p.mGlowDeep = SkColorSetRGB(55, 30, 85);
    p.v1 = SkColorSetRGB(0xFF, 0xFF, 0xFF);
    p.v2 = SkColorSetRGB(0x9F, 0xC4, 0xFF);
    p.v3 = SkColorSetRGB(0xFF, 0xD9, 0xF4);
    p.v4 = SkColorSetRGB(0xC8, 0xD9, 0xFF);
    p.vGlow = SkColorSetRGB(120, 180, 255);
    p.cavaMelTop = SkColorSetRGB(206, 185, 227);
    p.cavaMelBottom = SkColorSetRGB(77, 59, 110);
    p.cavaVivTop = SkColorSetRGB(159, 196, 255);
    p.cavaVivBottom = SkColorSetRGB(255, 217, 244);
    return p;
}

Palette Palette::fromHueSat(float h, float s) {
    Palette p;
    p.m1 = hslToRgb(h, clampSat(s, 0, 0.35f) * 0.15f, 0.95f);
    p.m2 = hslToRgb(h, clampSat(s, 0.3f, 0.8f), 0.64f);
    p.m3 = hslToRgb(h, clampSat(s, 0.3f, 0.65f), 0.32f);
    p.m4 = hslToRgb(h, clampSat(s, 0.25f, 0.6f), 0.8f);
    p.mGlow = p.m2;
    p.mGlowDeep = p.m3;
    p.v1 = hslToRgb(h, clampSat(s, 0, 0.3f) * 0.3f, 0.97f);
    p.v2 = hslToRgb(h, clampSat(s, 0.35f, 0.85f), 0.76f);
    p.v3 = hslToRgb(h + 35, clampSat(s, 0.3f, 0.7f), 0.85f);
    p.v4 = hslToRgb(h, clampSat(s, 0.3f, 0.7f), 0.82f);
    p.vGlow = p.v2;
    p.cavaMelTop = p.m4;
    p.cavaMelBottom = p.m3;
    p.cavaVivTop = p.v2;
    p.cavaVivBottom = p.v3;
    return p;
}

namespace art {

void initCodecs() {
    SkCodecs::Register(SkPngDecoder::Decoder());
    SkCodecs::Register(SkJpegDecoder::Decoder());
    SkCodecs::Register(SkWebpDecoder::Decoder());
    SkCodecs::Register(SkGifDecoder::Decoder());
    SkCodecs::Register(SkBmpDecoder::Decoder());
    SkCodecs::Register(SkIcoDecoder::Decoder());
    SkCodecs::Register(SkWbmpDecoder::Decoder());
}

sk_sp<SkImage> decode(const std::string& bytes) {
    if (bytes.empty()) return nullptr;
    auto data = SkData::MakeWithCopy(bytes.data(), bytes.size());
    auto codec = SkCodec::MakeFromData(data);
    if (!codec) return nullptr;
    auto [image, result] = codec->getImage();
    if (!image) return nullptr;
    return image->makeRasterImage(nullptr);
}

std::optional<Palette> paletteFrom(const sk_sp<SkImage>& image) {
    if (!image) return std::nullopt;
    const int size = 24;
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(size, size));
    if (!surface) return std::nullopt;
    surface->getCanvas()->drawImageRect(image, SkRect::MakeWH(size, size), SkSamplingOptions(SkFilterMode::kLinear));
    SkPixmap pm;
    if (!surface->peekPixels(&pm)) return std::nullopt;
    double r = 0, g = 0, b = 0;
    int n = 0;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            SkColor c = pm.getColor(x, y);
            if (SkColorGetA(c) < 200) continue;
            r += SkColorGetR(c);
            g += SkColorGetG(c);
            b += SkColorGetB(c);
            n++;
        }
    }
    if (!n) return std::nullopt;
    float h, s, l;
    rgbToHsl(static_cast<float>(r / n), static_cast<float>(g / n), static_cast<float>(b / n), h, s, l);
    return Palette::fromHueSat(h, s);
}

// ------------------------------------------------------------ disk cache

namespace {
constexpr size_t ART_CACHE_MAX_ENTRIES = 60;
struct Entry {
    std::string url;
    double savedAt = 0;
    std::string file; // empty = no bytes stored
};
std::vector<std::pair<std::string, Entry>> g_entries;

fs::path dir() { return utf8Path(storage::dataDir() + "art-cache"); }

double wallNow() {
    return static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

void persistIndex() {
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    for (auto& [k, e] : g_entries) j[k] = {{"url", e.url}, {"savedAt", e.savedAt}, {"file", e.file}};
    std::error_code ec;
    fs::create_directories(dir(), ec);
    std::ofstream(dir() / "index.json", std::ios::binary | std::ios::trunc) << j.dump();
}

std::string fileNameFor(const std::string& key) {
    size_t h = std::hash<std::string>{}(key);
    char buf[32];
    snprintf(buf, sizeof buf, "%016zx.img", h);
    return buf;
}
} // namespace

void loadCache() {
    g_entries.clear();
    try {
        std::ifstream in(dir() / "index.json", std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        auto j = nlohmann::ordered_json::parse(ss.str());
        for (auto& [k, v] : j.items())
            g_entries.emplace_back(k, Entry{v.value("url", std::string()), v.value("savedAt", 0.0), v.value("file", std::string())});
    } catch (...) {
    }
}

std::optional<Cached> getCached(const std::string& key) {
    for (auto& [k, e] : g_entries) {
        if (k != key) continue;
        Cached c{e.url, ""};
        if (!e.file.empty()) {
            static std::map<std::string, std::string> memory; // file name -> bytes
            auto it = memory.find(e.file + "|" + e.url);
            if (it == memory.end()) {
                std::ifstream in(dir() / e.file, std::ios::binary);
                std::stringstream ss;
                ss << in.rdbuf();
                if (memory.size() > 8) memory.clear();
                it = memory.emplace(e.file + "|" + e.url, ss.str()).first;
            }
            c.bytes = it->second;
        }
        return c;
    }
    return std::nullopt;
}

void saveCached(const std::string& key, const std::string& url, const std::string& bytes) {
    std::error_code ec;
    fs::create_directories(dir(), ec);
    Entry e{url, wallNow(), ""};
    if (!bytes.empty()) {
        e.file = fileNameFor(key);
        std::ofstream(dir() / e.file, std::ios::binary | std::ios::trunc) << bytes;
    } else {
        // Keep an existing file for the same URL (re-saving refreshes savedAt).
        for (auto& [k, old] : g_entries) if (k == key && old.url == url) e.file = old.file;
    }
    bool found = false;
    for (auto& [k, old] : g_entries) {
        if (k == key) {
            if (!old.file.empty() && old.file != e.file) fs::remove(dir() / old.file, ec);
            old = e;
            found = true;
        }
    }
    if (!found) g_entries.emplace_back(key, e);
    if (g_entries.size() > ART_CACHE_MAX_ENTRIES) {
        auto oldest = std::min_element(g_entries.begin(), g_entries.end(),
                                       [](auto& a, auto& b) { return a.second.savedAt < b.second.savedAt; });
        if (!oldest->second.file.empty()) fs::remove(dir() / oldest->second.file, ec);
        g_entries.erase(oldest);
    }
    persistIndex();
}

// ------------------------------------------------------------ URL loading

namespace {
struct Loaded {
    sk_sp<SkImage> image;
    std::string bytes;
};
std::map<std::string, Loaded> g_memory;           // main thread only
std::map<std::string, std::vector<std::function<void(sk_sp<SkImage>, const std::string&)>>> g_pending;
} // namespace

void loadUrl(const std::string& url, std::function<void(sk_sp<SkImage>, const std::string&)> done) {
    if (auto it = g_memory.find(url); it != g_memory.end()) {
        done(it->second.image, it->second.bytes);
        return;
    }
    auto& waiters = g_pending[url];
    waiters.push_back(std::move(done));
    if (waiters.size() > 1) return;
    runAsync([url] {
        HttpResponse r = httpGet(url, {}, 20000);
        std::string bytes = (r.status >= 200 && r.status < 300) ? std::move(r.body) : std::string();
        sk_sp<SkImage> img = decode(bytes);
        postToMain([url, img, bytes] {
            if (img) {
                if (g_memory.size() > 40) g_memory.clear();
                g_memory[url] = {img, bytes};
            }
            auto waiters = std::move(g_pending[url]);
            g_pending.erase(url);
            for (auto& w : waiters) w(img, img ? bytes : std::string());
        });
    });
}

} // namespace art
