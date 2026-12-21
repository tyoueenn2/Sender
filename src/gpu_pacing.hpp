#pragma once
#include <algorithm>
#include <cstdint>

namespace frame_sender {
// Call only after admitting an arrival at or beyond the previous deadline.
// A late wakeup should not permanently move the entire presentation schedule.
// Retain at most 1 ms (and at most 1/8 of the period) of lateness. Discard
// missed periods rather than accumulating credit across stalls.
inline int64_t next_gpu_deadline(int64_t due, int64_t acquired, int64_t period) {
    if (!period) return 0;
    const auto late = acquired - due;
    if (!due || late >= period) return acquired + period;
    const auto credit = std::min<int64_t>(period / 8, 1'000'000);
    return acquired + period - std::min(late, credit);
}

// Track what strict spacing would admit even while using average pacing.
// Change modes only after a sustained mismatch with sufficient fresh arrivals.
struct AdaptivePacing {
    int64_t window = 0, strict_due = 0, phase = 0;
    unsigned arrivals = 0, admitted = 0;
    bool average = false;

    void observe(int64_t due, int64_t at, int64_t period, bool enabled) {
        if (!enabled || !period || period > 50'000'000)
            return;
        if (!due || !window || at - due >= period * 2) {
            *this = {};
            window = at;
        }
        ++arrivals;
        if (at >= strict_due) {
            ++admitted;
            strict_due = next_gpu_deadline(strict_due, at, period);
        }
        if (at - window >= 500'000'000) {
            const double expected = double(at - window) / double(period);
            const bool use = arrivals >= expected && admitted < expected * (average ? .97 : .90);
            if (use != average) phase = 0;
            average = use;
            window = at;
            arrivals = admitted = 0;
        }
    }
    int64_t advance(int64_t due, int64_t at, int64_t period) {
        if (!average) return next_gpu_deadline(due, at, period);
        const auto tolerance = std::min<int64_t>(period / 8, 1'000'000);
        phase = !phase || at - phase >= period + tolerance ? at + period : phase + period;
        return std::max(phase, at + 3 * (period / 5));
    }
};
} // namespace frame_sender
