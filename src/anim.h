// CSS animation timing: cubic-bezier easing, keyframe segments, iteration
// and direction handling.
#pragma once

#include <algorithm>
#include <cmath>

struct CubicBezier {
    double x1, y1, x2, y2;
    constexpr CubicBezier(double a, double b, double c, double d) : x1(a), y1(b), x2(c), y2(d) {}

    double sampleX(double t) const { return ((1 - 3 * x2 + 3 * x1) * t + (3 * x2 - 6 * x1)) * t * t + 3 * x1 * t; }
    double sampleY(double t) const { return ((1 - 3 * y2 + 3 * y1) * t + (3 * y2 - 6 * y1)) * t * t + 3 * y1 * t; }
    double sampleDX(double t) const { return (3 * (1 - 3 * x2 + 3 * x1) * t + 2 * (3 * x2 - 6 * x1)) * t + 3 * x1; }

    double operator()(double x) const {
        if (x <= 0) return 0;
        if (x >= 1) return 1;
        double t = x;
        for (int i = 0; i < 8; i++) {
            double err = sampleX(t) - x;
            if (std::fabs(err) < 1e-7) return sampleY(t);
            double d = sampleDX(t);
            if (std::fabs(d) < 1e-6) break;
            t -= err / d;
        }
        double lo = 0, hi = 1;
        t = x;
        for (int i = 0; i < 40; i++) {
            double v = sampleX(t);
            if (std::fabs(v - x) < 1e-7) break;
            if (v < x) lo = t;
            else hi = t;
            t = (lo + hi) / 2;
        }
        return sampleY(t);
    }
};

namespace ease {
constexpr CubicBezier Ease{0.25, 0.1, 0.25, 1};
constexpr CubicBezier EaseIn{0.42, 0, 1, 1};
constexpr CubicBezier EaseOut{0, 0, 0.58, 1};
constexpr CubicBezier EaseInOut{0.42, 0, 0.58, 1};
} // namespace ease

inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

// Progress of a finite, `forwards`-filled animation: 0..1, or <0 before it starts.
inline double progressOnce(double now, double start, double duration, double delay = 0) {
    double t = now - start - delay;
    if (t < 0) return -1;
    if (duration <= 0) return 1;
    return std::min(1.0, t / duration);
}

// Directed progress of an infinite animation (alternate or normal); <0 in the delay.
inline double progressInfinite(double now, double start, double duration, bool alternate, double delay = 0) {
    double t = now - start - delay;
    if (t < 0) return -1;
    if (duration <= 0) return 0;
    double iters = t / duration;
    double it = std::floor(iters);
    double p = iters - it;
    if (alternate && static_cast<long long>(it) % 2 == 1) p = 1 - p;
    return p;
}

// Keyframes at offsets with per-segment easing (CSS applies the timing
// function within each keyframe interval).
template <size_t N>
inline double keyframes(double p, const double (&offsets)[N], const double (&values)[N], const CubicBezier& e) {
    if (p <= offsets[0]) return values[0];
    for (size_t i = 0; i + 1 < N; i++) {
        if (p <= offsets[i + 1]) {
            double local = (p - offsets[i]) / (offsets[i + 1] - offsets[i]);
            return lerp(values[i], values[i + 1], e(local));
        }
    }
    return values[N - 1];
}
