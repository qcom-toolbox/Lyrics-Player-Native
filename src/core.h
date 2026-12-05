// Main-thread plumbing shared by the whole app: a monotonic clock (the
// browser's performance.now()), setTimeout/setInterval, and a queue that
// worker threads use to hand results back to the main thread.
#pragma once

#include <filesystem>
#include <string>

// A UTF-8 string as a filesystem path (std::filesystem::u8path is deprecated in C++20).
inline std::filesystem::path utf8Path(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

double nowMs();

class MainLoop {
public:
    static MainLoop& get();

    // Thread-safe: run fn on the main thread at the next frame.
    void post(std::function<void()> fn);

    int setTimeout(std::function<void()> fn, double ms);
    int setInterval(std::function<void()> fn, double ms);
    void clear(int id);

    // Main thread, once per frame: queued work, then due timers.
    void run();

private:
    struct Timer {
        double due;
        double interval; // 0 = one-shot
        std::function<void()> fn;
    };
    std::mutex mutex_;
    std::vector<std::function<void()>> posted_;
    std::map<int, Timer> timers_;
    int nextId_ = 1;
};

inline int setTimeout(std::function<void()> fn, double ms) { return MainLoop::get().setTimeout(std::move(fn), ms); }
inline int setInterval(std::function<void()> fn, double ms) { return MainLoop::get().setInterval(std::move(fn), ms); }
inline void clearTimer(int id) { MainLoop::get().clear(id); }
inline void postToMain(std::function<void()> fn) { MainLoop::get().post(std::move(fn)); }

// Runs fn on a detached worker thread.
void runAsync(std::function<void()> fn);
