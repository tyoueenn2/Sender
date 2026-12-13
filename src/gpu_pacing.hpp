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
} // namespace frame_sender
