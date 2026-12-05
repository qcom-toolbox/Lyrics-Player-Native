#include "core.h"

#include <SDL3/SDL.h>

#include <thread>

double nowMs() { return static_cast<double>(SDL_GetTicksNS()) / 1e6; }

MainLoop& MainLoop::get() {
    static MainLoop loop;
    return loop;
}

void MainLoop::post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        posted_.push_back(std::move(fn));
    }
    // Wake the main loop if it's blocked waiting for events.
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e);
}

int MainLoop::setTimeout(std::function<void()> fn, double ms) {
    int id = nextId_++;
    timers_[id] = Timer{nowMs() + (ms > 0 ? ms : 0), 0, std::move(fn)};
    return id;
}

int MainLoop::setInterval(std::function<void()> fn, double ms) {
    int id = nextId_++;
    double every = ms > 1 ? ms : 1;
    timers_[id] = Timer{nowMs() + every, every, std::move(fn)};
    return id;
}

void MainLoop::clear(int id) { timers_.erase(id); }

void MainLoop::run() {
    std::vector<std::function<void()>> work;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        work.swap(posted_);
    }
    for (auto& fn : work) fn();

    // Timers fire in due order, like the browser's; a timer added while
    // running waits for the next frame.
    double now = nowMs();
    for (;;) {
        int bestId = 0;
        double bestDue = 0;
        for (auto& [id, t] : timers_) {
            if (t.due <= now && (!bestId || t.due < bestDue)) {
                bestId = id;
                bestDue = t.due;
            }
        }
        if (!bestId) break;
        auto it = timers_.find(bestId);
        std::function<void()> fn = it->second.fn;
        if (it->second.interval > 0) {
            it->second.due += it->second.interval;
            if (it->second.due <= now) it->second.due = now + it->second.interval;
        } else {
            timers_.erase(it);
        }
        fn();
        now = nowMs();
        // Anything this frame added with a 0 delay also runs now.
    }
}

void runAsync(std::function<void()> fn) { std::thread(std::move(fn)).detach(); }
