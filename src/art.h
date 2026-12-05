// Cover art: download + decode, the art cache (app.js's pear-art-cache-v1,
// kept as files instead of data URLs), and the lyric palette taken from the
// cover's average colour (setAlbumPalette).
#pragma once

#include "include/core/SkColor.h"
#include "include/core/SkImage.h"

#include <functional>
#include <optional>
#include <string>

struct Palette {
    // Melancholic gradient stops, glow and deep glow.
    SkColor m1, m2, m3, m4, mGlow, mGlowDeep;
    // Vivid gradient stops and glow.
    SkColor v1, v2, v3, v4, vGlow;
    // Uptempo bars: [top, bottom] per theme.
    SkColor cavaMelTop, cavaMelBottom, cavaVivTop, cavaVivBottom;

    static Palette defaults();
    static Palette fromHueSat(float h, float s);
};

namespace art {

void initCodecs();
sk_sp<SkImage> decode(const std::string& bytes);

// Average colour of the image drawn at 24x24 → palette, or nullopt when
// there are no opaque pixels.
std::optional<Palette> paletteFrom(const sk_sp<SkImage>& image);

// Disk cache: key → {url, bytes}.
struct Cached {
    std::string url;
    std::string bytes; // empty = known URL, bytes not stored
};
void loadCache();
std::optional<Cached> getCached(const std::string& key);
void saveCached(const std::string& key, const std::string& url, const std::string& bytes);

constexpr size_t ART_MAX_BLOB_BYTES = 280000;

// Fetches a URL (memory-cached like the browser's image cache) and decodes it
// on a worker; done runs on the main thread with the image or null.
void loadUrl(const std::string& url, std::function<void(sk_sp<SkImage>, const std::string& bytes)> done);

} // namespace art
