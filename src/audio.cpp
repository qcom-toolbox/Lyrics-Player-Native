#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"

#include "audio.h"

#include "core.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <deque>
#include <mutex>

#ifdef __linux__
#include <cstdio>
#endif

namespace {

constexpr double PI = 3.14159265358979323846;

constexpr double CAVA_MIN_HZ = 40;
constexpr double CAVA_MAX_HZ = 14000;
constexpr float CAVA_FALL_PER_SEC = 1.4f;

constexpr size_t ONSET_HISTORY_FRAMES = 45;
constexpr double ONSET_SENSITIVITY = 1.6;
constexpr double ONSET_MIN_FLUX = 0.03;
constexpr double KICK_COOLDOWN_MS = 150;
constexpr double SNARE_COOLDOWN_MS = 120;
constexpr double KICK_DECAY_SEC = 0.15;
constexpr double SNARE_DECAY_SEC = 0.11;

const char* SYSTEM_AUDIO_SOURCE = "system";
const char* DEFAULT_INPUT_SOURCE = "default";

// Mono samples from the capture thread; the analysers read the newest ones.
class Ring {
public:
    void write(const float* interleaved, int frames, int channels) {
        std::lock_guard<std::mutex> lock(m_);
        for (int i = 0; i < frames; i++) {
            float sum = 0;
            for (int c = 0; c < channels; c++) sum += interleaved[i * channels + c];
            buf_[pos_] = sum / static_cast<float>(channels);
            pos_ = (pos_ + 1) % buf_.size();
        }
    }
    void latest(std::vector<float>& out, size_t n) {
        std::lock_guard<std::mutex> lock(m_);
        out.resize(n);
        size_t start = (pos_ + buf_.size() - n) % buf_.size();
        for (size_t i = 0; i < n; i++) out[i] = buf_[(start + i) % buf_.size()];
    }
    void clear() {
        std::lock_guard<std::mutex> lock(m_);
        std::fill(buf_.begin(), buf_.end(), 0.f);
    }

private:
    std::mutex m_;
    std::vector<float> buf_ = std::vector<float>(16384, 0.f);
    size_t pos_ = 0;
};

void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2 * PI / static_cast<double>(len);
        std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t j = 0; j < len / 2; j++) {
                auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Web Audio AnalyserNode.getByteFrequencyData, per the spec: Blackman
// window, |X|/N, smoothing over time, dB, then scaled to a byte.
class Analyser {
public:
    Analyser(size_t fftSize, double smoothing, double minDb, double maxDb)
        : n_(fftSize), smoothing_(smoothing), minDb_(minDb), maxDb_(maxDb), smoothed_(fftSize / 2, 0.0),
          window_(fftSize), bins(fftSize / 2, 0) {
        for (size_t i = 0; i < n_; i++) {
            double x = static_cast<double>(i) / static_cast<double>(n_);
            window_[i] = 0.42 - 0.5 * std::cos(2 * PI * x) + 0.08 * std::cos(4 * PI * x);
        }
    }
    size_t fftSize() const { return n_; }
    void reset() { std::fill(smoothed_.begin(), smoothed_.end(), 0.0); }

    void getByteFrequencyData(Ring& ring) {
        ring.latest(samples_, n_);
        data_.assign(n_, {0, 0});
        for (size_t i = 0; i < n_; i++) data_[i] = {samples_[i] * window_[i], 0};
        fft(data_);
        const double range = maxDb_ - minDb_;
        for (size_t k = 0; k < n_ / 2; k++) {
            double mag = std::abs(data_[k]) / static_cast<double>(n_);
            double s = smoothing_ * smoothed_[k] + (1 - smoothing_) * mag;
            if (!std::isfinite(s)) s = 0;
            smoothed_[k] = s;
            double db = s > 0 ? 20 * std::log10(s) : -1e9;
            double v = 255.0 / range * (db - minDb_);
            bins[k] = static_cast<uint8_t>(std::clamp(std::floor(v), 0.0, 255.0));
        }
    }

private:
    size_t n_;
    double smoothing_, minDb_, maxDb_;
    std::vector<double> smoothed_;
    std::vector<double> window_;
    std::vector<float> samples_;
    std::vector<std::complex<double>> data_;

public:
    std::vector<uint8_t> bins;
};

double bandLevel(const std::vector<uint8_t>& bins, double loHz, double hiHz, double binHz) {
    long lo = std::max(1L, static_cast<long>(std::floor(loHz / binHz)));
    long hi = std::min(static_cast<long>(bins.size()), std::max(lo + 1, static_cast<long>(std::ceil(hiHz / binHz))));
    double sum = 0;
    for (long i = lo; i < hi; i++) sum += bins[static_cast<size_t>(i)];
    return sum / static_cast<double>(hi - lo) / 255.0;
}

bool detectOnset(std::deque<double>& history, double flux, double level, double sinceLastMs, double minLevel,
                 double cooldownMs) {
    flux = std::max(0.0, flux);
    history.push_back(flux);
    if (history.size() > ONSET_HISTORY_FRAMES) history.pop_front();
    double mean = 0;
    for (double f : history) mean += f;
    mean /= static_cast<double>(history.size());
    double variance = 0;
    for (double f : history) variance += (f - mean) * (f - mean);
    variance /= static_cast<double>(history.size());
    return flux > mean + ONSET_SENSITIVITY * std::sqrt(variance) && flux > ONSET_MIN_FLUX && level > minLevel &&
           sinceLastMs > cooldownMs;
}

#ifdef __linux__
std::string runCommand(const char* cmd) {
    std::string out;
    FILE* p = popen(cmd, "r");
    if (!p) return out;
    char buf[512];
    while (fgets(buf, sizeof buf, p)) out += buf;
    pclose(p);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}
bool isMonitor(const ma_device_info& d) {
    std::string name = d.name;
    std::string id = d.id.pulse;
    return name.rfind("Monitor of ", 0) == 0 || (id.size() > 8 && id.compare(id.size() - 8, 8, ".monitor") == 0);
}
#endif

} // namespace

struct Audio::Impl {
    ma_context context{};
    bool contextOk = false;
    ma_device device{};
    bool deviceOk = false;
    bool tapOk = false;
    Ring ring;
    double sampleRate = 48000;
    std::atomic<bool> ended{false};

    Analyser cava{4096, 0.55, -85, -20};
    Analyser beatA{1024, 0.0, -90, -15};

    // beat state (createBeatState)
    double prevBass = 0, prevMid = 0;
    std::deque<double> kickFlux, snareFlux;
    double lastKick = 0, lastSnare = 0, lastFrame = 0;

    int startToken = 0;
    bool running = false;

    void resetBeat(Audio& a) {
        prevBass = prevMid = 0;
        kickFlux.clear();
        snareFlux.clear();
        lastKick = lastSnare = lastFrame = 0;
        a.kick = a.snare = a.bass = 0;
        a.shakeDir = 1;
    }

    std::vector<ma_device_info> captureDevices() {
        std::vector<ma_device_info> out;
        if (!contextOk) return out;
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 np = 0, nc = 0;
        if (ma_context_get_devices(&context, &playback, &np, &capture, &nc) != MA_SUCCESS) return out;
        for (ma_uint32 i = 0; i < nc; i++) {
#ifdef __linux__
            if (isMonitor(capture[i])) continue; // offered as "System Audio"
#endif
            out.push_back(capture[i]);
        }
        return out;
    }

    static void onData(ma_device* dev, void*, const void* input, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        if (input) self->ring.write(static_cast<const float*>(input), static_cast<int>(frames), dev->capture.channels);
    }
    static void onNotify(const ma_device_notification* n) {
        auto* self = static_cast<Impl*>(n->pDevice->pUserData);
        if (n->type == ma_device_notification_type_stopped || n->type == ma_device_notification_type_unlocked) {
            if (n->type == ma_device_notification_type_stopped) self->ended = true;
        }
    }

    // Opens a miniaudio device; returns an error message or "".
    std::string openDevice(ma_device_type type, const ma_device_id* id) {
        ma_device_config cfg = ma_device_config_init(type);
        cfg.capture.format = ma_format_f32;
        cfg.capture.channels = 0;
        cfg.capture.pDeviceID = id;
        cfg.sampleRate = 0;
        cfg.dataCallback = onData;
        cfg.notificationCallback = onNotify;
        cfg.pUserData = this;
        cfg.periodSizeInMilliseconds = 10;
        if (type == ma_device_type_loopback) cfg.playback.pDeviceID = nullptr;
        ma_result r = ma_device_init(&context, &cfg, &device);
        if (r != MA_SUCCESS) return ma_result_description(r);
        deviceOk = true;
        sampleRate = device.sampleRate;
        r = ma_device_start(&device);
        if (r != MA_SUCCESS) {
            ma_device_uninit(&device);
            deviceOk = false;
            return ma_result_description(r);
        }
        return "";
    }

    void close() {
        if (deviceOk) {
            ma_device_uninit(&device);
            deviceOk = false;
        }
#ifdef __APPLE__
        if (tapOk) {
            macStopSystemTap();
            tapOk = false;
        }
#endif
        ended = false;
    }
};

Audio::Audio() : impl_(std::make_unique<Impl>()) {
    impl_->contextOk = ma_context_init(nullptr, 0, nullptr, &impl_->context) == MA_SUCCESS;
}

Audio::~Audio() {
    stop();
    if (impl_->contextOk) ma_context_uninit(&impl_->context);
}

bool Audio::supportsSystemAudio() const {
#if defined(_WIN32)
    return true;
#elif defined(__APPLE__)
    return macSystemTapSupported();
#else
    return impl_->contextOk && impl_->context.backend == ma_backend_pulseaudio;
#endif
}

std::vector<AudioSourceOption> Audio::sources(const std::string& saved) {
    std::vector<AudioSourceOption> out;
    if (supportsSystemAudio()) out.push_back({SYSTEM_AUDIO_SOURCE, "System Audio"});
    out.push_back({DEFAULT_INPUT_SOURCE, "Default Input"});
    int i = 0;
    for (auto& d : impl_->captureDevices()) {
        i++;
        std::string name = d.name;
        out.push_back({name, name.empty() ? "Input " + std::to_string(i) : name});
    }
    bool listed = std::any_of(out.begin(), out.end(), [&](auto& o) { return o.value == saved; });
    if (!listed) out.push_back({saved, "Saved Input"});
    return out;
}

bool Audio::running() const { return impl_->running; }

void Audio::start(const std::string& source, std::function<void(const std::string&)> onStatus) {
    stop();
    int token = impl_->startToken;
    onStatus("Connecting audio…");
    Impl* im = impl_.get();
    std::string err;
    if (!im->contextOk) {
        err = "no audio system";
    } else if (source == SYSTEM_AUDIO_SOURCE) {
#if defined(_WIN32)
        err = im->openDevice(ma_device_type_loopback, nullptr);
#elif defined(__APPLE__)
        double rate = 48000;
        if (macStartSystemTap([im](const float* d, int frames, int ch) { im->ring.write(d, frames, ch); }, rate, err)) {
            im->tapOk = true;
            im->sampleRate = rate;
        }
#else
        // PulseAudio / PipeWire (pipewire-pulse): the default output's
        // monitor, which is what the speakers are playing.
        std::string sink = runCommand("LC_ALL=C pactl get-default-sink 2>/dev/null");
        const ma_device_id* id = nullptr;
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 np = 0, nc = 0;
        ma_device_id chosen{};
        if (ma_context_get_devices(&im->context, &playback, &np, &capture, &nc) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < nc && !id; i++) {
                if (!sink.empty() && std::string(capture[i].id.pulse) == sink + ".monitor") {
                    chosen = capture[i].id;
                    id = &chosen;
                }
            }
            for (ma_uint32 i = 0; i < nc && !id; i++) {
                if (isMonitor(capture[i])) {
                    chosen = capture[i].id;
                    id = &chosen;
                }
            }
        }
        if (!id) err = "no PulseAudio/PipeWire monitor source found — install PulseAudio or pipewire-pulse";
        else err = im->openDevice(ma_device_type_capture, id);
#endif
    } else if (source == DEFAULT_INPUT_SOURCE) {
        err = im->openDevice(ma_device_type_capture, nullptr);
    } else {
        ma_device_id chosen{};
        bool found = false;
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 np = 0, nc = 0;
        if (ma_context_get_devices(&im->context, &playback, &np, &capture, &nc) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < nc; i++) {
                if (source == capture[i].name) {
                    chosen = capture[i].id;
                    found = true;
                    break;
                }
            }
        }
        err = found ? im->openDevice(ma_device_type_capture, &chosen) : "Requested device not found";
    }
    if (token != impl_->startToken) return;
    if (!err.empty()) {
        im->close();
        onStatus("Audio unavailable: " + err);
        return;
    }
    im->running = true;
    im->cava.reset();
    im->beatA.reset();
    onStatus("");
}

void Audio::stop() {
    impl_->startToken++;
    impl_->close();
    impl_->running = false;
    impl_->ring.clear();
    cavaLevels.fill(0);
    impl_->resetBeat(*this);
}

void Audio::update(double now) {
    Impl* im = impl_.get();
    double dt = std::min(0.1, (now - (im->lastFrame ? im->lastFrame : now)) / 1000.0);
    im->lastFrame = now;
    kick *= static_cast<float>(std::exp(-dt / KICK_DECAY_SEC));
    snare *= static_cast<float>(std::exp(-dt / SNARE_DECAY_SEC));

    if (im->running) {
        // detectBeats
        im->beatA.getByteFrequencyData(im->ring);
        double binHz = im->sampleRate / static_cast<double>(im->beatA.fftSize());
        double b = bandLevel(im->beatA.bins, 40, 150, binHz);
        double mid = bandLevel(im->beatA.bins, 1500, 5000, binHz);
        if (detectOnset(im->kickFlux, b - im->prevBass, b, now - im->lastKick, 0.2, KICK_COOLDOWN_MS)) {
            im->lastKick = now;
            kick = 1;
        }
        if (detectOnset(im->snareFlux, mid - im->prevMid, mid, now - im->lastSnare, 0.15, SNARE_COOLDOWN_MS)) {
            im->lastSnare = now;
            snare = 1;
            shakeDir = -shakeDir;
        }
        im->prevBass = b;
        im->prevMid = mid;
        double swell = std::max(0.0, (b - 0.35) / 0.65);
        bass += static_cast<float>((swell - bass) * 0.2);
    }

    // drawCava's level update
    if (im->running) im->cava.getByteFrequencyData(im->ring);
    double binHz = im->running ? im->sampleRate / static_cast<double>(im->cava.fftSize()) : 1;
    double ratio = CAVA_MAX_HZ / CAVA_MIN_HZ;
    for (int i = 0; i < CAVA_BARS_PER_SIDE; i++) {
        float target = 0;
        if (im->running) {
            double loHz = CAVA_MIN_HZ * std::pow(ratio, static_cast<double>(i) / CAVA_BARS_PER_SIDE);
            double hiHz = CAVA_MIN_HZ * std::pow(ratio, static_cast<double>(i + 1) / CAVA_BARS_PER_SIDE);
            long lo = static_cast<long>(std::floor(loHz / binHz));
            long hi = std::min(static_cast<long>(im->cava.bins.size()),
                               std::max(lo + 1, static_cast<long>(std::ceil(hiHz / binHz))));
            int peak = 0;
            for (long k = lo; k < hi; k++) peak = std::max(peak, static_cast<int>(im->cava.bins[static_cast<size_t>(k)]));
            double tilt = 1 + (static_cast<double>(i) / CAVA_BARS_PER_SIDE) * 0.4;
            target = static_cast<float>(std::min(1.0, std::max(0.0, (peak / 255.0 - 0.12) / 0.88) * tilt));
        }
        float level = cavaLevels[static_cast<size_t>(i)];
        cavaLevels[static_cast<size_t>(i)] =
            target > level ? target : std::max(target, level - CAVA_FALL_PER_SEC * static_cast<float>(dt));
    }
}

bool Audio::consumeDisconnected() {
    if (impl_->running && impl_->ended.exchange(false)) return true;
    return false;
}
