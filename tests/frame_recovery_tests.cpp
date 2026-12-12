#include "../src/frame_wire.hpp"
#include <iostream>
#include <stdexcept>

using namespace frame_sender;

static void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

static void reject(const CapturedFrame& frame, uint64_t session = 1) {
    auto result = send_frame_fragments(frame, session, 0, [](auto, auto) -> size_t {
        throw std::runtime_error("invalid frame reached transport");
    });
    check(!result.complete && !result.bytes && !result.datagrams, "invalid send accounting");
}

static void exercise(PixelFormat format, unsigned bpp) {
    CapturedFrame frame{339, 12, 0x123456789abcdefLL, format, {}};
    frame.pixels.resize(339 * 12 * bpp);
    reject(frame, 0);
    frame.pixels.pop_back();
    reject(frame);
    frame.pixels.resize(339 * 12 * bpp + 1);
    reject(frame);
    frame.pixels.pop_back();

    constexpr size_t stride = 1352;
    const size_t count = (frame.pixels.size() + stride - 1) / stride;
    for (size_t failure = 0; failure < count; ++failure) {
        for (bool partial : {false, true}) {
            size_t calls = 0;
            auto failed = send_frame_fragments(frame, 9, 0xffffffffu, [&](auto header, auto data) {
                const size_t size = header.size() + data.size();
                return calls++ == failure ? (partial ? size - 1 : size_t{0}) : size;
            });
            check(!failed.complete && calls == failure + 1, "continued after send failure");
            check(failed.datagrams == failure && failed.bytes == failure * 1400, "partial send counted");

            // Sequence wraps to zero. A new frame must start at fragment zero.
            size_t n = 0;
            auto recovered = send_frame_fragments(frame, 9, 0, [&](auto h, auto data) {
                check(h[16] == 0 && h[17] == 0 && h[18] == 0 && h[19] == 0, "stale sequence");
                check(h[20] == 1 && h[21] == 0x23 && h[26] == 0xcd && h[27] == 0xef, "timestamp truncated");
                check(h[36] == 0 && h[37] == n && data.data() == frame.pixels.data() + n * stride,
                      "wrong restart position");
                ++n;
                return h.size() + data.size();
            });
            check(recovered.complete && n == count && recovered.datagrams == count &&
                  recovered.bytes == frame.pixels.size() + count * 48, "recovery incomplete");
        }
    }
}

int main() {
    try {
        reject({1025, 1, 0, PixelFormat::bgra, std::vector<uint8_t>(4100)});
        reject({1, 1025, 0, PixelFormat::rgb24, std::vector<uint8_t>(3075)});
        reject({1, 1, 0, PixelFormat(255), {1, 2, 3}});
        exercise(PixelFormat::bgra, 4);
        exercise(PixelFormat::rgb24, 3);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
