// Manual Windows benchmark. Synthetic memory DCs only, no screen access.
// g++ -O3 -std=c++20 -static tests/gdi_benchmark.cpp -lgdi32 -o gdi_benchmark.exe
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "../src/gdi_pacing.hpp"
#include "../src/readback.hpp"
#include <cstdio>
#include <vector>

using namespace frame_sender;
static int64_t stamp() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Surface {
    HDC dc = CreateCompatibleDC(nullptr);
    void* pixels = nullptr;
    HBITMAP bitmap;
    HGDIOBJ previous;
    explicit Surface(int size) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size;
        info.bmiHeader.biHeight = -size;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!dc || !bitmap || !(previous = SelectObject(dc, bitmap)))
            throw std::runtime_error("DIB setup failed");
    }
    ~Surface() {
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};

static void run(int pass, int fps, bool updated) {
    constexpr int size = 640;
    Surface src(size), dst(size);
    CapturedFrame frame;
    frame.width = frame.height = size;
    GdiPacing pacing;
    pacing.set_rate(fps);
    const auto interval = frame_interval_ns(fps);
    int64_t next = 0, previous = 0, total = 0;
    std::vector<int64_t> periods;
    const int count = fps;
    periods.reserve(count);
    for (int i = -5; i < count;) {
        const auto now = stamp();
        if (updated) {
            if (pacing.wait_if_early(now)) continue;
        } else if (now < next) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(std::min<int64_t>(16'000'000, next - now)));
            continue;
        }
        *static_cast<uint32_t*>(src.pixels) = uint32_t(i) & 255;
        auto start = stamp();
        if (!BitBlt(dst.dc, 0, 0, size, size, src.dc, 0, 0, SRCCOPY) || !GdiFlush())
            throw std::runtime_error("GDI copy failed");
        if (updated) pacing.started(start);
        else next = stamp() + interval;
        read_pixels(frame, dst.pixels, size * 4, true);
        if (frame.pixels[0] != uint8_t(i) || frame.pixels[3] != 255)
            throw std::runtime_error("Pixel mismatch");
        if (i >= 0) {
            if (start - previous < interval) throw std::runtime_error("Exceeded frame cap");
            periods.push_back(start - previous);
            total += periods.back();
        }
        previous = start;
        ++i;
    }
    std::sort(periods.begin(), periods.end());
    std::printf("%d,%d,%s,%.2f,%.3f,%.3f\n", pass, fps, updated ? "new" : "old",
                count * 1e9 / total, periods[count / 2] / 1e6, periods[(95 * count - 1) / 100] / 1e6);
    std::fflush(stdout);
}

int main() {
    std::puts("pass,cap,version,fps,median_ms,p95_ms");
    for (int pass : {1, 2})
        for (int fps : {60, 120, 240})
            for (bool updated : {false, true})
                run(pass, fps, pass == 1 ? updated : !updated);
}
