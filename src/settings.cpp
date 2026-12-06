#include "settings.h"

#include "core.h"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::map<std::string, std::string> g_values;
bool g_dirty = false;
int g_saveTimer = 0;

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeFileAtomic(const fs::path& p, const std::string& data) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << data;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
}

fs::path storagePath() { return utf8Path(storage::dataDir() + "storage.json"); }
fs::path settingsPath() { return utf8Path(storage::dataDir() + "settings.json"); }

} // namespace

namespace storage {

std::string dataDir() {
    static std::string dir;
    if (dir.empty()) {
        // PEARLYRICS_DATA_DIR: keep settings and caches somewhere else
        // (a portable copy, or a demo that must not touch your own).
        if (const char* env = SDL_getenv("PEARLYRICS_DATA_DIR"); env && *env) {
            dir = env;
            if (dir.back() != '/' && dir.back() != '\\') dir += '/';
            std::error_code ec;
            fs::create_directories(utf8Path(dir), ec);
            return dir;
        }
        char* p = SDL_GetPrefPath("qcom-toolbox", "PearLyrics");
        dir = p ? p : "./";
        SDL_free(p);
    }
    return dir;
}

void load() {
    g_values.clear();
    try {
        json j = json::parse(readFile(storagePath()));
        for (auto& [k, v] : j.items()) {
            if (v.is_string()) g_values[k] = v.get<std::string>();
        }
    } catch (...) {
    }
}

std::optional<std::string> get(const std::string& key) {
    auto it = g_values.find(key);
    if (it == g_values.end()) return std::nullopt;
    return it->second;
}

void flush() {
    if (!g_dirty) return;
    g_dirty = false;
    json j = json::object();
    for (auto& [k, v] : g_values) j[k] = v;
    writeFileAtomic(storagePath(), j.dump());
}

static void scheduleSave() {
    g_dirty = true;
    if (g_saveTimer) return;
    g_saveTimer = setTimeout([] {
        g_saveTimer = 0;
        flush();
    }, 400);
}

void set(const std::string& key, const std::string& value) {
    auto it = g_values.find(key);
    if (it != g_values.end() && it->second == value) return;
    g_values[key] = value;
    scheduleSave();
}

void remove(const std::string& key) {
    if (g_values.erase(key)) scheduleSave();
}

} // namespace storage

namespace renderSettings {

Values load() {
    Values v;
    try {
        json j = json::parse(readFile(settingsPath()));
        if (j.contains("gpuAcceleration") && j["gpuAcceleration"].is_boolean()) v.gpuAcceleration = j["gpuAcceleration"];
        if (j.contains("vsync") && j["vsync"].is_boolean()) v.vsync = j["vsync"];
    } catch (...) {
    }
    return v;
}

void save(const std::string& key, bool enabled) {
    json j = json::object();
    try {
        j = json::parse(readFile(settingsPath()));
        if (!j.is_object()) j = json::object();
    } catch (...) {
    }
    j[key] = enabled;
    writeFileAtomic(settingsPath(), j.dump(2));
}

} // namespace renderSettings
