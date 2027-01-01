#include "../src/capture_options.hpp"
#include "../src/crop_damage.hpp"
#include "../src/readback.hpp"
#include "../src/frame_notification.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../src/gdi_pacing.hpp"

#include "../src/gpu_pacing.hpp"
#include <algorithm>
#include <future>
#include <iostream>
#include <limits>
#include <stdexcept>

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

static void test_crop_damage() {
    using namespace frame_sender;
    struct Rect { int left, top, right, bottom; };
    const Crop crop{10, 20, 5, 7};
    const Rect outside[] = {{2,20,10,27}, {15,20,17,25}, {10,1,15,20}, {10,27,15,30}};
    check(crop_unchanged<Rect>(crop, outside, sizeof outside), "Edge contact changed crop");
    check(!crop_unchanged<Rect>(crop, {}, 0), "Missing metadata reused a crop");
    check(!crop_unchanged<Rect>(crop, outside, sizeof outside + 24), "Move metadata ignored");
    check(!crop_unchanged<Rect>(crop, outside, sizeof outside - 1), "Invalid metadata length");
    for (Rect r : {Rect{9,19,11,21}, Rect{14,26,16,28}, Rect{10,20,15,27},
                   Rect{12,22,13,23}, Rect{0,0,100,100}, Rect{-1,0,1,1}, Rect{0,0,0,1}}) {
        const Rect dirty[] = {outside[0], r};
        check(!crop_unchanged<Rect>(crop, dirty, sizeof dirty), "Unsafe crop reuse");
    }
}

static void test_gpu_deadlines() {
    for (int hz : {144,165,180,240,360}) {
        frame_sender::AdaptivePacing pacing;
        int accepted = 0;
        int64_t due = 0;
        constexpr int64_t step = 1'000'000'000 / 120;
        for (int i=0; i<5*hz; ++i) {
            const int64_t at=1'000'000'000LL + i*1'000'000'000LL/hz;
            pacing.observe(due,at,step,true);
            if(at<due) continue;
            if(i>=hz) ++accepted;
            due=pacing.advance(due,at,step);
        }
        check(accepted>=478 && accepted<=481,"Average rate for non-divisible sources");
        check(pacing.average==(hz<240),"Keep stable integer ratios");
    }
    using namespace frame_sender;
    constexpr int64_t start = 2'000'000'000, period = 10'000'000;
    check(next_gpu_deadline(0, start, 0) == 0, "Uncapped mode");
    check(next_gpu_deadline(0, start, period) == start + period, "Initial rate or reset");
    check(next_gpu_deadline(start, start + 300'000, period) == start + period,
          "Small arrival delay should not move the schedule");
    check(next_gpu_deadline(start, start + 5'000'000, period) == start + 14'000'000,
          "Lateness credit must be bounded to one millisecond");
    check(next_gpu_deadline(start, start + period, period) == start + 2 * period,
          "Missed intervals must not accumulate");
    for (double fps : {1e-9, 29.97, 60., 120., 240., 1000.}) {
        const auto step = frame_interval_ns(fps);
        const auto gap = step - std::min<int64_t>(step / 8, 1'000'000);
        check(next_gpu_deadline(start, start + step / 2, step) == start + step / 2 + gap,
              "Minimum adjacent gap");
        if (fps < 1) continue;
        int64_t due = 0, accepted = 0, last = 0;
        // Four candidate arrivals per interval with reproducible jitter.
        for (int i = 0; i < 20000; ++i) {
            const auto t = start + i * step / 4 + (i * 7919 % 50000);
            if (t < due) continue;
            check(!last || t - last >= gap, "Adjacent frames too close");
            check(t - start >= accepted * step, "Average cap exceeded");
            due = next_gpu_deadline(due, t, step);
            last = t;
            ++accepted;
        }
    }
    // A late presentation alternating with an on-time one used to drop every
    // other on-time arrival. Every tick in this trace has its own budget.
    int64_t next = 0;
    for (int i = 0; i < 500; ++i) {
        const auto t = start + i * period + (i % 2) * 100'000;
        check(t >= next, "Lost a frame after a small scheduling delay");
        next = next_gpu_deadline(next, t, period);
    }
}

int main() {
    try {
        using namespace frame_sender;
        GdiPacing pacing;
        pacing.set_rate(0);
        check(!pacing.wait_if_early(0), "First capture must be immediate");
        pacing.started(100);
        check(pacing.remaining(100) == 16'000'000, "Low FPS must return to the control loop");
        check(pacing.remaining(5'000'100) == frame_interval_ns(60) - 5'000'000,
              "GDI copy time must count toward the default interval");
        pacing.set_rate(240);
        check(!pacing.remaining(100), "Rate changes must discard the old deadline");
        pacing.started(200);
        check(pacing.remaining(200 + frame_interval_ns(240) - 1) == 1, "Early frame");
        check(!pacing.remaining(200 + frame_interval_ns(240)), "Deadline should be inclusive");
        pacing.started(50'000'000);
        check(pacing.remaining(50'000'000) == frame_interval_ns(240), "No catch-up burst");
        pacing.set_rate(1e-9);
        pacing.started(100);
        check(pacing.remaining(101) == 16'000'000, "Time-lapse wait must be bounded");
        check(parse_capture_method("dxgi") == CaptureMethod::dxgi, "DXGI selection failed");
        check(parse_capture_method("wgc") == CaptureMethod::wgc, "WGC selection failed");
        check(parse_capture_method("gdi") == CaptureMethod::gdi, "GDI selection failed");
        test_crop_damage();
        test_gpu_deadlines();
        for (const auto name : {"", "auto", "DXGI", "printwindow", "gdi ", "unknown"})
            check(!parse_capture_method(name), "Invalid capture method was accepted");
        for (size_t i = 0; i < capture_methods.size(); ++i) {
            const auto& info = capture_methods[i];
            check(!info.description.empty(), "Capture method lacks a description");
            for (size_t j = 0; j < i; ++j)
                check(info.name != capture_methods[j].name, "Duplicate method name");
        }

        std::array<uint8_t, 12> pixels{1, 2, 3, 255, 4, 5, 6, 0, 7, 8, 9, 128};
        const auto rgb_size = pack_rgb24(pixels);
        const std::array<uint8_t, 9> rgb{3, 2, 1, 6, 5, 4, 9, 8, 7};
        check(rgb_size == rgb.size() && std::ranges::equal(rgb, std::span(pixels).first(rgb_size)),
              "In-place RGB24 conversion changed pixel ordering");

        for (uint16_t width : {1, 7, 15, 16, 17, 31, 32, 33, 319, 320, 641, 1024}) {
            for (int pad : {0, 1, 64}) {
                const size_t pitch = width * 4 + pad;
                std::vector<uint8_t> source(pitch * 5 + 1);
                for (size_t i = 0; i < source.size(); ++i) source[i] = uint8_t((i * 37 + 13) % 251);
                for (auto fmt : {PixelFormat::bgra, PixelFormat::rgb24}) for (bool opaque : {true, false}) {
                    CapturedFrame frame{width, 5, 0, fmt, {}};
                    read_pixels(frame, source.data() + 1, pitch, opaque);
                    std::vector<uint8_t> expected;
                    for (int y = 0; y < 5; ++y)
                        for (int x = 0; x < width; ++x) {
                            const auto* p = source.data() + 1 + y*pitch + x*4;
                            if (fmt == PixelFormat::rgb24) expected.insert(expected.end(), {p[2],p[1],p[0]});
                            else expected.insert(expected.end(), {p[0],p[1],p[2],uint8_t(opaque ? 255 : p[3])});
                        }
                    check(frame.pixels == expected, "Pitched readback changed pixel data");
                }
            }
        }

        auto crop = center_crop(1920, 1080, 320, 320);
        check(crop && crop->left == 800 && crop->top == 380 &&
              crop->width == 320 && crop->height == 320, "Square crop is not centered");
        crop = center_crop(1920, 1080, 321, 159);
        check(crop && crop->left == 799 && crop->top == 460, "Odd rectangular crop changed pixels");
        check(-1920 + int(crop->left) == -1121 && -1080 + int(crop->top) == -620,
              "Negative monitor origin was lost");
        crop = center_crop(1080, 1920, 159, 321);
        check(crop && crop->left == 460 && crop->top == 799, "Portrait crop is not centered");
        crop = center_crop(1, 1, 1, 1);
        check(crop && crop->left == 0 && crop->top == 0, "1x1 crop failed");
        crop = center_crop(1920, 1080, 1920, 1080);
        check(crop && crop->left == 0 && crop->top == 0, "Full display crop failed");
        for (const auto dimensions : {std::array<uint32_t, 4>{1920, 1080, 0, 320},
                                     {1920, 1080, 320, 0}, {1920, 1080, 1921, 320},
                                     {1920, 1080, 320, 1081}, {0, 0, 1, 1}})
            check(!center_crop(dimensions[0], dimensions[1], dimensions[2], dimensions[3]),
                  "Invalid crop was accepted");
        crop = center_crop(std::numeric_limits<uint32_t>::max(), 1080, 1, 1);
        check(crop && crop->left == 2147483647u, "Large source dimensions overflowed");
        FrameNotification notification;
        const auto initial = notification.snapshot();
        notification.frame_arrived();
        const auto arrived = notification.wait(initial.sequence, FrameNotification::Clock::now());
        check(arrived.sequence == initial.sequence + 1 && !arrived.closed, "Lost an early frame notification");
        const auto idle = notification.wait(arrived.sequence, FrameNotification::Clock::now());
        check(idle.sequence == arrived.sequence && !idle.closed, "Idle wait changed notification state");
        notification.close();
        check(notification.wait(idle.sequence, FrameNotification::Clock::now()).closed,
              "Closure did not satisfy the wait predicate");
        for (bool close : {false, true}) {
            FrameNotification live;
            std::promise<void> entered;
            auto ready = entered.get_future();
            auto waiter = std::async(std::launch::async, [&] {
                entered.set_value();
                return live.wait(0, FrameNotification::Clock::now() + std::chrono::seconds(4));
            });
            ready.wait();
            if (close)
                live.close();
            else
                live.frame_arrived();
            check(waiter.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
                  "Capture did not wake for a producer notification");
            const auto result = waiter.get();
            check(result.closed == close && result.sequence == (close ? 0 : 1),
                  "Capture woke with the wrong producer state");
        }
        std::cout << "Capture selection, descriptions and exact center-crop geometry passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
