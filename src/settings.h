// localStorage stand-in: string keys and values, the same keys the Electron
// app uses, saved as JSON in the app's data folder. Also the main process's
// settings.json (GPU acceleration, VSync), which is read before the window
// opens.
#pragma once

#include <optional>
#include <string>

namespace storage {

void load();
std::optional<std::string> get(const std::string& key);
void set(const std::string& key, const std::string& value);
void remove(const std::string& key);
// Writes pending changes to disk (also done shortly after every set).
void flush();

std::string dataDir();  // per-user app data folder, with trailing separator

} // namespace storage

namespace renderSettings {
struct Values {
    bool gpuAcceleration = true;
    bool vsync = true;
};
Values load();
void save(const std::string& key, bool enabled);
} // namespace renderSettings
