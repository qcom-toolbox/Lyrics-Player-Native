// Uptempo mode audio: capture (system loopback or an input device), a
// faithful copy of Web Audio's AnalyserNode, the cava bar levels and the
// kick/snare onset detector from app.js.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct AudioSourceOption {
    std::string value;
    std::string label;
};

class Audio {
public:
    static constexpr int CAVA_BARS_PER_SIDE = 40;

    Audio();
    ~Audio();

    bool supportsSystemAudio() const;
    // Options for the Audio Source menu, like populateAudioSources().
    std::vector<AudioSourceOption> sources(const std::string& savedValue);

    // Starts capturing; status callbacks run on the main thread.
    // onStatus("") = running.
    void start(const std::string& source, std::function<void(const std::string&)> onStatus);
    void stop();
    bool running() const;
    // True once after the capture device stops on its own (unplugged).
    bool consumeDisconnected();

    // Per frame (updateUptempo): decays, beat detection, bar levels.
    void update(double nowMs);

    float kick = 0, snare = 0, bass = 0;
    int shakeDir = 1;
    std::array<float, CAVA_BARS_PER_SIDE> cavaLevels{};

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// macOS system audio (CoreAudio process tap, macOS 14.2+).
#ifdef __APPLE__
using TapCallback = std::function<void(const float* interleaved, int frames, int channels)>;
bool macStartSystemTap(TapCallback cb, double& sampleRate, std::string& error);
void macStopSystemTap();
bool macSystemTapSupported();
#endif
