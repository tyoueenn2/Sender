#pragma once
#include "audio.h"
#include <bit>
#include <cstdint>
// SUA1: fixed-size little endian packets, timestamps in monotonic microseconds.
// Ping and pong use only the first 40 bytes, never PCM.
namespace spike_wire {
constexpr unsigned port = 39572, header = 40;
enum Kind : uint8_t { pcm = 1, ping = 2, pong = 3 };
static_assert(std::endian::native == std::endian::little);
struct Packet {
    char magic[4] = {'S', 'U', 'A', '1'};
    uint8_t kind = pcm, gap = 0;
    uint16_t reserved = 0;
    uint64_t session = 0;
    uint32_t sequence = 0, pad = 0;
    uint64_t origin = 0, remote = 0;
    int16_t samples[240]{};
    bool valid(int length, Kind expected) const {
        return length == int(expected == pcm ? sizeof(Packet) : header) &&
               !memcmp(magic, "SUA1", 4) && session && kind == expected && origin && gap <= 1 &&
               !reserved && !pad;
    }
    void encode(const Block &b, double now) {
        origin = uint64_t(b.t * 1e6);
        remote = uint64_t(now * 1e6);
        for (int i = 0; i < 240; i++)
            samples[i] = int16_t(clamp(b.x[i], -1.f, 1.f) * 32767);
    }
};
static_assert(sizeof(Packet) == 520 && offsetof(Packet, samples) == header);
struct Stream {
    uint64_t session = 0, received = 0, missed = 0, reordered = 0, pending = 0;
    uint32_t last = 0;
    double offset = 0, rtt = 0, syncTime = 0, age = 0;
    bool sync(const Packet &p, double now) {
        if (!pending || p.session != session || p.origin != pending || !p.remote)
            return false;
        double sent = pending / 1e6;
        pending = 0;
        double roundTrip = now - sent;
        if (roundTrip < 0 || roundTrip > .1)
            return false;
        if (!syncTime || roundTrip <= rtt * 1.15 || now - syncTime > 5) {
            offset = (sent + now) * .5 - p.remote / 1e6;
            rtt = roundTrip;
            syncTime = now;
        }
        return true;
    }
    bool decode(const Packet &p, double now, Block &b, bool &gap) {
        if (p.remote < p.origin || p.remote - p.origin > 500000)
            return false;
        if (p.session != session) {
            gap |= session != 0;
            *this = {};
            session = p.session;
            offset = now - p.remote / 1e6;
        }
        if (received) {
            uint32_t delta = p.sequence - last;
            if (!delta || delta >= 0x80000000u) {
                reordered++;
                return false;
            }
            missed += delta - 1;
            gap |= delta > 1;
        }
        last = p.sequence;
        received++;
        gap |= p.gap != 0;
        b.t = p.origin / 1e6 + offset;
        age = now - b.t;
        if (age < -.005 || age > .5) {
            gap = true;
            offset = now - p.remote / 1e6;
            syncTime = 0;
            return false;
        }
        for (int i = 0; i < 240; i++)
            b.x[i] = p.samples[i] / 32767.f;
        return true;
    }
};
} // namespace spike_wire
