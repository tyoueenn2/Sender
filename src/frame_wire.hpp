#pragma once

#include "capture_options.hpp"
#include "cursor.hpp"
#include <algorithm>
#include <span>
#include <vector>

namespace frame_sender {

inline constexpr uint16_t frame_stride = 1352;
inline constexpr size_t frame_header_size = 48;

// Non-owning bytes for one synchronous submission. Callers keep the
// backing vector or mapped staging texture alive until write returns.
struct FrameView {
    uint16_t width = 0;
    uint16_t height = 0;
    int64_t capture_ns = 0;
    PixelFormat format = PixelFormat::bgra;
    std::span<const uint8_t> pixels;
};

struct CapturedFrame {
    uint16_t width = 0;
    uint16_t height = 0;
    int64_t capture_ns = 0;
    PixelFormat format = PixelFormat::bgra;
    std::vector<uint8_t> pixels;

    operator FrameView() const { return {width, height, capture_ns, format, pixels}; }
};

struct SendResult {
    bool complete = false;
    uint32_t datagrams = 0;
    uint64_t bytes = 0;
};

inline std::array<uint8_t, frame_header_size> encode_frame_header(const FrameView& frame, uint64_t session,
                                                           uint32_t sequence, uint16_t index, uint16_t count,
                                                           uint32_t offset) {
    using cursor_protocol::put32;
    using cursor_protocol::put64;
    const auto put16 = [](uint8_t* out, uint16_t value) {
        out[0] = uint8_t(value >> 8);
        out[1] = uint8_t(value);
    };
    std::array<uint8_t, frame_header_size> header{};
    std::memcpy(header.data(), "UVF1", 4);
    header[4] = 1;
    header[5] = uint8_t(frame.format);
    put16(header.data() + 6, uint16_t(frame_header_size));
    put64(header.data() + 8, session);
    put32(header.data() + 16, sequence);
    put64(header.data() + 20, uint64_t(frame.capture_ns));
    put16(header.data() + 28, frame.width);
    put16(header.data() + 30, frame.height);
    put32(header.data() + 32, uint32_t(frame.pixels.size()));
    put16(header.data() + 36, index);
    put16(header.data() + 38, count);
    put32(header.data() + 40, offset);
    put16(header.data() + 44, frame_stride);
    return header;
}

inline uint16_t fragment_count(const FrameView& frame, uint64_t session) {
    const auto format = frame.format;
    if (!session || !frame.width || !frame.height || frame.width > 1024 || frame.height > 1024 ||
        format < PixelFormat::rgb24 || format > PixelFormat::jpeg98)
        return {};
    const auto bytes = frame.pixels.size();
    const auto n = size_t(frame.width) * frame.height;
    if (format == PixelFormat::jpeg98 ? (bytes < 4 || bytes > 4 * 1024 * 1024)
        : bytes != n * (format == PixelFormat::bgra ? 4 : format == PixelFormat::rgb24 ? 3 : 2))
        return {};

    return uint16_t((bytes + frame_stride - 1) / frame_stride);
}

// Submit one frame's datagrams. A partial/error send abandons the frame.
template <class Send>
SendResult send_frame_fragments(const FrameView& frame, uint64_t session, uint32_t sequence,
                                Send&& send) {
    const auto count = fragment_count(frame, session);
    if (!count) return {};
    const auto bytes = uint32_t(frame.pixels.size());
    SendResult result;
    const std::span<const uint8_t> pixels(frame.pixels);
    for (uint16_t index = 0; index < count; ++index) {
        const uint32_t offset = uint32_t(index) * frame_stride;
        const auto payload = pixels.subspan(offset, std::min<uint32_t>(frame_stride, bytes - offset));
        const auto header = encode_frame_header(frame, session, sequence, index, count, offset);
        const auto sent = send(std::span<const uint8_t>(header), payload);
        if (sent != header.size() + payload.size())
            return result;
        ++result.datagrams;
        result.bytes += sent;
    }
    result.complete = true;
    return result;
}
} // namespace frame_sender
