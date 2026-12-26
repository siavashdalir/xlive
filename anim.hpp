// anim.hpp - Xlight animation engine core. No X11 / cairo dependency.
//
//   Animated   : one float that glides toward a target (time-based, interruptible)
//   Tickable   : anything that wants to be woken up at a given time
//   Scheduler  : sleeps when nothing animates; hands the main loop its poll() timeout
//
// Idle cost is zero: when no Tickable is queued the main loop blocks forever in poll().
#pragma once
#include <algorithm>
#include <cmath>
#include <ctime>
#include <vector>

namespace anim {

constexpr double kFrameMs = 1000.0 / 60.0;

// Global accessibility preference. It is intentionally dependency-free so every
// Animated value (including retained widgets) observes the same setting.
inline bool& reduced_motion_flag() {
    static bool enabled = false;
    return enabled;
}
inline bool reduced_motion() { return reduced_motion_flag(); }
inline void set_reduced_motion(bool enabled) { reduced_motion_flag() = enabled; }

inline double now_ms() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

// ---------------------------------------------------------------- easing
enum class Ease { Linear, OutCubic, InOutCubic, OutBack, OutElastic };

inline double ease(Ease e, double t) {
    t = std::clamp(t, 0.0, 1.0);
    switch (e) {
    case Ease::Linear:     return t;
    case Ease::OutCubic:   { double u = 1 - t; return 1 - u * u * u; }
    case Ease::InOutCubic: return t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
    case Ease::OutBack:    { const double c1 = 1.70158, c3 = c1 + 1; double u = t - 1;
                             return 1 + c3 * u * u * u + c1 * u * u; }
    case Ease::OutElastic: { if (t == 0 || t == 1) return t;
                             return std::pow(2, -10 * t) * std::sin((t * 10 - 0.75) * (2 * M_PI / 3)) + 1; }
    }
    return t;
}

// ---------------------------------------------------------------- Animated
// go() always starts from the CURRENT value, so reversing mid-animation is seamless.
struct Animated {
    double v = 0, from = 0, to = 0, t0 = 0, dur = 0;
    Ease   e = Ease::OutCubic;
    bool   running = false;

    void set(double x) { v = from = to = x; running = false; }

    void go(double target, double ms, Ease ease_ = Ease::OutCubic, double now = now_ms()) {
        if (target == to && (running || v == target)) return;
        from = v; to = target; t0 = now; dur = ms; e = ease_;
        running = ms > 0 && !reduced_motion();
        if (!running) { v = target; from = to = target; }
    }

    // Advance. Returns true if the value changed (=> something must be redrawn).
    bool step(double now) {
        if (!running) return false;
        // Switching the global preference to reduced motion also completes any
        // animation already in flight instead of letting it continue to glide.
        if (reduced_motion()) { v = from = to; running = false; return true; }
        double t = (now - t0) / dur;
        if (t >= 1) { v = to; running = false; return true; }
        v = from + (to - from) * ease(e, t);
        return true;
    }
};

// ---------------------------------------------------------------- scheduler
struct Tickable {
    double due    = 0;      // monotonic ms at which tick() should run next
    bool   queued = false;
    // Return true to stay queued. Set `due` to when you want to run again
    // (default: next frame). A periodic widget (clock) sets it to the next second.
    virtual bool tick(double now) = 0;
    virtual ~Tickable() {}
};

class Scheduler {
    std::vector<Tickable*> q;
public:
    void wake(Tickable* t, double now = now_ms()) {
        t->due = now;
        if (!t->queued) { t->queued = true; q.push_back(t); }
    }
    void remove(Tickable* t) {
        if (!t->queued) return;
        q.erase(std::remove(q.begin(), q.end(), t), q.end());
        t->queued = false;
    }
    bool idle() const { return q.empty(); }

    // Milliseconds until the earliest due tickable; -1 = sleep until an X event arrives.
    int timeout_ms(double now) const {
        if (q.empty()) return -1;
        double m = 1e300;
        for (auto* t : q) m = std::min(m, t->due);
        double d = m - now;
        return d <= 0 ? 0 : (int)std::ceil(d);
    }

    void run(double now) {
        for (size_t i = 0; i < q.size();) {
            Tickable* t = q[i];
            if (t->due > now) { ++i; continue; }
            bool keep = t->tick(now);
            if (keep && t->due <= now) t->due = now + kFrameMs;   // never spin
            if (!keep) { t->queued = false; q[i] = q.back(); q.pop_back(); }
            else ++i;
        }
    }
};

} // namespace anim
