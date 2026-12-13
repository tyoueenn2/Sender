// Windows: g++ -std=c++20 -O2 -static tests/gpu_cadence_benchmark.cpp -o cadence.exe
// Replay each arrival against both policies. No desktop capture, GPU work or UDP.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../src/capture_options.hpp"
#include "../src/gpu_pacing.hpp"
#include <chrono>
#include <cstdio>
#include <vector>

using namespace frame_sender;
static int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

static void measure(HANDLE timer, int source, int cap, int pass) {
    const int64_t interval = frame_interval_ns(cap);
    const int64_t epoch = now_ns() + 10'000'000;
    std::vector<int64_t> times;
    times.reserve(3 * source);
    // One wakeup per simulated presentation, dropping timer ticks missed by the OS.
    for (int i = 0; i < 3 * source; ++i) {
        const auto due = epoch + i * 1'000'000'000LL / source;
        const auto delay = due - now_ns();
        if (delay <= 0) continue;
        LARGE_INTEGER timeout{};
        timeout.QuadPart = -((delay + 99) / 100);
        if (!SetWaitableTimer(timer, &timeout, 0, nullptr, nullptr, FALSE) ||
            WaitForSingleObject(timer, 1000) != WAIT_OBJECT_0)
            throw std::runtime_error("Timer failed");
        times.push_back(now_ns());
    }
    for (bool updated : {false,true}) {
        int64_t next = 0, previous = 0;
        std::vector<double> gaps;
        for (const auto t : times) {
            if (t < next) continue;
            if (previous) gaps.push_back(double(t - previous) / 1e6);
            previous = t;
            next = updated ? next_gpu_deadline(next, t, interval) : t + interval;
        }
        if (gaps.empty() || previous - times.front() < int64_t(gaps.size()) * interval)
            throw std::runtime_error("Rate invariant failed");
        std::sort(gaps.begin(), gaps.end());
        std::printf("%d,%d,%d,%s,%zu,%zu,%.2f,%.3f,%.3f\n",pass,source,cap,updated?"new":"old",
                    times.size(),gaps.size()+1,(gaps.size()+1)/3.,gaps.front(),gaps[(95*gaps.size()-1)/100]);
        std::fflush(stdout);
    }
}

int main() {
    HANDLE timer = CreateWaitableTimerExW(nullptr,nullptr,0x2,TIMER_MODIFY_STATE | SYNCHRONIZE);
    if (!timer) return 1;
    std::puts("pass,source_hz,cap,method,arrivals,accepted,accepted_fps,min_gap_ms,p95_gap_ms");
    for (int pass : {1,2}) {
        for (int rate : {60,120,240}) measure(timer, rate, rate, pass);
        measure(timer, 240, 120, pass);
        measure(timer, 144, 60, pass);
        measure(timer, 60, 120, pass);
    }
    CloseHandle(timer);
}
