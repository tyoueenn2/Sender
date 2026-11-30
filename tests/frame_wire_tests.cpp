#include "../src/frame_wire.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace frame_sender;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

uint32_t be(std::span<const uint8_t> bytes) {
    uint32_t result = 0;
    for (uint8_t byte : bytes)
        result = (result << 8) | byte;
    return result;
}

void verify_frame(uint16_t width, uint16_t height, PixelFormat format) {
    constexpr uint64_t session = 0x0102030405060708;
    constexpr uint32_t sequence = 0xffffffff;
    constexpr size_t stride = 1352;
    CapturedFrame frame{width, height, 0x10203040, format, {}};
    frame.pixels.resize(size_t(width) * height * (format == PixelFormat::bgra ? 4 : 3));
    for (size_t i = 0; i < frame.pixels.size(); ++i)
        frame.pixels[i] = uint8_t((i * 23 + i / stride) % 251);

    const size_t expected_count = (frame.pixels.size() + stride - 1) / stride;
    size_t calls = 0, covered = 0;
    const auto verify_datagram = [&](auto header, auto payload) {
        check(header.size() == 48 && std::memcmp(header.data(), "UVF1", 4) == 0 && header[4] == 1,
              "Invalid frame preamble");
        check(header[5] == uint8_t(format) && be(header.subspan(6, 2)) == 48 &&
              be(header.subspan(8, 4)) == 0x01020304 && be(header.subspan(12, 4)) == 0x05060708 &&
              be(header.subspan(16, 4)) == sequence && be(header.subspan(20, 4)) == 0 &&
              be(header.subspan(24, 4)) == 0x10203040, "Frame identity, timestamp or format changed");
        check(be(header.subspan(28, 2)) == width && be(header.subspan(30, 2)) == height &&
              be(header.subspan(32, 4)) == frame.pixels.size() &&
              be(header.subspan(36, 2)) == calls && be(header.subspan(38, 2)) == expected_count &&
              be(header.subspan(40, 4)) == covered && be(header.subspan(44, 2)) == stride &&
              be(header.subspan(46, 2)) == 0, "Fragment geometry is inconsistent");
        check(covered < frame.pixels.size() && payload.size() == std::min(stride, frame.pixels.size() - covered),
              "Incorrect fragment payload length");
        check(std::equal(payload.begin(), payload.end(), frame.pixels.data() + covered),
              "Pixels were omitted or reordered");
        ++calls;
        covered += payload.size();
        return header.size() + payload.size();
    };

    if (expected_count > 2) {
        for (const bool partial : {false, true}) {
            size_t attempts = 0;
            auto dropped = send_frame_fragments(frame, session, 17, [&](auto header, auto payload) -> size_t {
                const auto size = header.size() + payload.size();
                return ++attempts == 2 ? (partial ? size - 1 : 0) : size;
            });
            check(attempts == 2 && !dropped.complete && dropped.datagrams == 1 && dropped.bytes == 1400,
                  "A failed fragment must abort the frame and count only complete datagrams");
        }
    }
    auto result = send_frame_fragments(frame, session, sequence, verify_datagram);
    check(result.complete && calls == expected_count && result.datagrams == calls &&
          covered == frame.pixels.size() && result.bytes == covered + calls * 48,
          "Frame did not finish with the correct number of bytes after a failed send");
}
} // namespace

int main() {
    try {
        verify_frame(1, 1, PixelFormat::bgra);
        verify_frame(338, 1, PixelFormat::bgra); // Exactly one full fragment.
        verify_frame(339, 1, PixelFormat::bgra);
        verify_frame(1024, 1024, PixelFormat::bgra);
        verify_frame(1024, 1024, PixelFormat::rgb24);
        CapturedFrame empty{1, 1, 0, PixelFormat::bgra, {}};
        auto result = send_frame_fragments(empty, 1, 0, [](auto, auto) -> size_t {
            throw std::runtime_error("An empty frame reached the UDP writer");
        });
        check(!result.complete && !result.datagrams && !result.bytes, "An empty frame was reported as sent");
        std::cout << "UVF1 geometry, payload boundaries, backpressure and recovery passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
