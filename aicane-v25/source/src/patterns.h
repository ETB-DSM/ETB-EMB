#pragma once
#include <optional>
#include <vector>

enum class Pattern { Straight, PrepareLeft, PrepareRight, Left, Right, Obstacle,
                     OcrSearching, Arrived, Error, SensorFault, Notice };
// Bits are indexes in the GPIO request, not BCM pin numbers.
inline unsigned motor_mask(Pattern p, bool dual) {
    if (!dual || p == Pattern::Left || p == Pattern::PrepareLeft) return 1u;
    if (p == Pattern::Right || p == Pattern::PrepareRight) return 2u;
    return 3u;
}
inline const char* motor_side(Pattern p, bool dual) {
    if (!dual) return "single";
    const unsigned mask = motor_mask(p, true);
    return mask == 1 ? "left" : mask == 2 ? "right" : "both";
}
struct Pulse { bool on; double seconds; };

inline int pattern_priority(Pattern p) {
    if (p == Pattern::Obstacle) return 100;
    if (p == Pattern::SensorFault) return 95;
    if (p == Pattern::Error) return 90;
    if (p == Pattern::Arrived) return 80;
    if (p == Pattern::Notice) return 70;
    return 10;
}

inline std::vector<Pulse> pattern_pulses(Pattern p) {
    int count = 1;
    double on = 0.10, gap = 0.10;
    switch (p) {
        case Pattern::Straight: break;
        case Pattern::PrepareLeft: count = 2; on = 0.08; break;
        case Pattern::PrepareRight: count = 2; on = 0.22; break;
        case Pattern::Left: count = 3; on = 0.08; break;
        case Pattern::Right: count = 3; on = 0.22; break;
        case Pattern::Obstacle: count = 3; on = 0.12; gap = 0.08; break;
        case Pattern::Notice: count = 1; on = 0.08; gap = 0.70; break;
        case Pattern::OcrSearching: count = 2; on = 0.05; gap = 0.08; break;
        case Pattern::Arrived: count = 2; on = 0.35; gap = 0.20; break;
        case Pattern::Error: count = 4; on = 0.08; gap = 0.08; break;
        case Pattern::SensorFault: count = 2; on = 0.40; gap = 0.30; break;
    }
    std::vector<Pulse> out;
    for (int i = 0; i < count; ++i) {
        out.push_back({true, on});
        out.push_back({false, gap});
    }
    return out;
}

// Pure monotonic-time player: no sleeps, queues, threads or GPIO access.
class PatternPlayback {
public:
    bool start(Pattern pattern, double now) {
        update(now);
        if (active_ && pattern_priority(pattern) <= pattern_priority(*active_)) return false;
        active_ = pattern;
        pulses_ = pattern_pulses(pattern);
        started_ = now;
        return true;
    }
    bool update(double now) {
        if (!active_) return false;
        double elapsed = now - started_;
        for (const auto& pulse : pulses_) {
            if (elapsed < pulse.seconds) return pulse.on;
            elapsed -= pulse.seconds;
        }
        cancel();
        return false;
    }
    unsigned outputs(double now, bool dual) {
        if (!update(now)) return 0;
        return motor_mask(*active_, dual);
    }
    void cancel() { active_.reset(); pulses_.clear(); }
    void cancel_navigation() {
        if (active_ && pattern_priority(*active_) < 70) cancel();
    }
    std::optional<Pattern> active() const { return active_; }
private:
    std::optional<Pattern> active_;
    std::vector<Pulse> pulses_;
    double started_ = 0;
};
