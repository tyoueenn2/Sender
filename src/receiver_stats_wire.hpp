#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace receiver_stats_wire {
constexpr size_t query_size = 24, reply_size = 64;
constexpr int64_t period_ns = 500'000'000, freshness_ns = 1'600'000'000;
constexpr uint32_t unavailable = UINT32_MAX;
enum Flag : uint8_t { video_live = 1, model_ready = 2, model_loading = 4, mouse_ready = 8,
                      armed = 16, active = 32, error = 64 };

struct Query {
    uint64_t session = 0, token = 0;
};
struct Sample {
    Query query;
    uint8_t flags = 0;
    uint16_t width = 0, height = 0;
    uint32_t video_mfps = 0, detection_mfps = 0;
    uint32_t capture_p95_us = unavailable, inference_p95_us = unavailable, last_frame_us = unavailable;
    uint32_t completed = 0, incomplete = 0, stale = 0;
};

inline void put(uint8_t* out, size_t length, uint64_t value) {
    while (length) {
        out[--length] = uint8_t(value);
        value >>= 8;
    }
}
inline uint64_t get(const uint8_t* in, size_t length) {
    uint64_t value = 0;
    for (size_t i = 0; i < length; ++i)
        value = (value << 8) | in[i];
    return value;
}
inline std::array<uint8_t, query_size> encode(Query query) {
    std::array<uint8_t, query_size> p{};
    std::memcpy(p.data(), "UVIQ", 4);
    p[4] = 1;
    put(p.data() + 8, 8, query.session);
    put(p.data() + 16, 8, query.token);
    return p;
}
inline std::optional<Query> parse_query(std::span<const uint8_t> p, uint64_t session) {
    if (p.size() != query_size || std::memcmp(p.data(), "UVIQ", 4) || get(p.data() + 4, 4) != 0x01000000)
        return {};
    const Query query{get(p.data() + 8, 8), get(p.data() + 16, 8)};
    return session && query.session == session && query.token ? std::optional{query} : std::nullopt;
}
inline std::array<uint8_t, reply_size> encode(const Sample& s) {
    std::array<uint8_t, reply_size> p{};
    std::memcpy(p.data(), "UVIR", 4);
    p[4] = 1;
    p[5] = s.flags;
    put(p.data() + 8, 8, s.query.session);
    put(p.data() + 16, 8, s.query.token);
    put(p.data() + 24, 2, s.width);
    put(p.data() + 26, 2, s.height);
    const std::array fields{s.video_mfps, s.detection_mfps, s.capture_p95_us, s.inference_p95_us,
                            s.last_frame_us, s.completed, s.incomplete, s.stale};
    for (size_t i = 0; i < fields.size(); ++i)
        put(p.data() + 28 + i * 4, 4, fields[i]);
    return p;
}
inline std::optional<Sample> parse_sample(std::span<const uint8_t> p, Query expected) {
    if (p.size() != reply_size || std::memcmp(p.data(), "UVIR", 4) || p[4] != 1 || (p[5] & 0x80) ||
        p[6] || p[7] || get(p.data() + 60, 4) || !expected.session || !expected.token ||
        expected.session != get(p.data() + 8, 8) || expected.token != get(p.data() + 16, 8))
        return {};
    return Sample{expected, p[5], uint16_t(get(p.data() + 24, 2)), uint16_t(get(p.data() + 26, 2)),
                  uint32_t(get(p.data() + 28, 4)), uint32_t(get(p.data() + 32, 4)),
                  uint32_t(get(p.data() + 36, 4)), uint32_t(get(p.data() + 40, 4)),
                  uint32_t(get(p.data() + 44, 4)), uint32_t(get(p.data() + 48, 4)),
                  uint32_t(get(p.data() + 52, 4)), uint32_t(get(p.data() + 56, 4))};
}
} // namespace receiver_stats_wire
