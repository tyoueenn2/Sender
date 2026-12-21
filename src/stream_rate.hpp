#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace stream_rate {
constexpr std::size_t packet_size = 32;
constexpr uint16_t max_fps = 1000;
constexpr int64_t renewal_ns = 250'000'000;
constexpr int64_t lease_ns = 1'500'000'000;

struct Request {
    uint64_t session;
    uint64_t revision;
    uint16_t fps; // Zero restores the Sender's configured rate.
    uint8_t format = 0; // 1..4 select a UVF1 format for the lease.
    bool operator==(const Request&) const = default;
};

inline std::array<uint8_t, packet_size> encode(Request request, bool acknowledgment = false) {
    std::array<uint8_t, packet_size> bytes{};
    std::memcpy(bytes.data(), acknowledgment ? "UVA1" : "UVT1", 4);
    bytes[4] = request.format ? 2 : 1;
    bytes[5] = request.format;
    for (int i = 0; i < 8; ++i) {
        bytes[15 - i] = uint8_t(request.session >> (i * 8));
        bytes[23 - i] = uint8_t(request.revision >> (i * 8));
    }
    bytes[24] = uint8_t(request.fps >> 8);
    bytes[25] = uint8_t(request.fps);
    return bytes;
}

inline std::optional<Request> decode(std::span<const uint8_t> bytes, uint64_t session,
                                     bool acknowledgment = false) {
    if (bytes.size() != packet_size || !session ||
        std::memcmp(bytes.data(), acknowledgment ? "UVA1" : "UVT1", 4) || (bytes[4] == 1 ? bytes[5] != 0 : bytes[4] != 2 || bytes[5] < 1 || bytes[5] > 4) ||
        bytes[6] || bytes[7])
        return std::nullopt;
    for (std::size_t i = 26; i < packet_size; ++i)
        if (bytes[i])
            return std::nullopt;
    Request request{};
    for (std::size_t i = 8; i < 16; ++i) {
        request.session = (request.session << 8) | bytes[i];
        request.revision = (request.revision << 8) | bytes[i + 8];
    }
    request.format = bytes[5];
    request.fps = uint16_t(uint16_t(bytes[24]) << 8 | bytes[25]);
    if (request.session != session || !request.revision || request.fps > max_fps)
        return std::nullopt;
    return request;
}
} // namespace stream_rate
