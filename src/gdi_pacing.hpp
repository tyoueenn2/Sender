#pragma once
#include "capture_options.hpp"
#include <algorithm>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace frame_sender {
// Poll deadlines are measured from capture start. Never repay a missed
// interval with a burst, and keep returning to the control loop at low FPS.
class GdiPacing {
    int64_t interval_ns_ = 0;
    int64_t next_ns_ = 0;
#ifdef _WIN32
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803 or later).
    static constexpr DWORD high_resolution = 0x00000002;
    HANDLE timer_ = CreateWaitableTimerExW(nullptr, nullptr, high_resolution,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
#endif

  public:
    GdiPacing() = default;
    GdiPacing(const GdiPacing&) = delete;
    GdiPacing& operator=(const GdiPacing&) = delete;
    ~GdiPacing() {
#ifdef _WIN32
        if (timer_) CloseHandle(timer_);
#endif
    }

    void set_rate(double fps) {
        interval_ns_ = frame_interval_ns(fps == 0 ? 60 : fps);
        next_ns_ = 0;
    }

    void started(int64_t now) { next_ns_ = now + interval_ns_; }

    int64_t remaining(int64_t now) const {
        return std::clamp<int64_t>(next_ns_ - now, 0, 16'000'000);
    }

    bool wait_if_early(int64_t now) {
        const auto delay = remaining(now);
        if (!delay) return false;
#ifdef _WIN32
        LARGE_INTEGER due{};
        due.QuadPart = -((delay + 99) / 100);
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE) &&
            WaitForSingleObject(timer_, 16) != WAIT_FAILED)
            return true;
#endif
        // Older systems and unavailable timers retain the original sleep path.
        std::this_thread::sleep_for(std::chrono::nanoseconds(delay));
        return true;
    }
};
} // namespace frame_sender
