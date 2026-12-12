#include "../src/udp_frames.hpp"
#include <iostream>
#include <stdexcept>

using namespace frame_sender;

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void exercise(unsigned requested) {
    SOCKET rx = socket(AF_INET, SOCK_DGRAM, 0);
    SOCKET tx = socket(AF_INET, SOCK_DGRAM, 0);
    check(rx != INVALID_SOCKET && tx != INVALID_SOCKET, "socket");
    DWORD timeout = 1000;
    int bytes = 1024 * 1024;
    check(!setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof timeout), "timeout");
    check(!setsockopt(rx, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&bytes), sizeof bytes), "receive buffer");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof addr;
    check(!bind(rx, reinterpret_cast<sockaddr*>(&addr), length), "bind");
    check(!getsockname(rx, reinterpret_cast<sockaddr*>(&addr), &length), "getsockname");
    check(!connect(tx, reinterpret_cast<sockaddr*>(&addr), length), "connect");
    u_long nonblocking = 1;
    check(!ioctlsocket(tx, FIONBIO, &nonblocking), "nonblocking");
    UdpFrameWriter writer(tx, requested);
    check(writer.batch_size() == 1 || writer.batch_size() == requested, "batch size");
    check(!writer.write({}, 77, 1).complete, "invalid frame");
    std::array<uint8_t, 2048> packet{};
    auto read = [&] {
        return recv(rx, reinterpret_cast<char*>(packet.data()), int(packet.size()), 0);
    };
    uint32_t seq = 0;
    for (auto fmt : {PixelFormat::bgra, PixelFormat::rgb24}) {
        for (unsigned width : {1, 337, 338, 339, 676, 1015}) {
            // 338 x 8 BGRA is exactly one full eight-datagram send.
            CapturedFrame f{uint16_t(width), 8, 12345, fmt, {}};
            f.pixels.resize(width * 8 * (fmt == PixelFormat::bgra ? 4 : 3));
            for (size_t i=0; i<f.pixels.size(); ++i) f.pixels[i] = uint8_t((i*37 + seq) % 251);
            ++seq;
            auto result = writer.write(f, 77, seq);
            if (!result.complete && writer.batch_size() == 1 && requested > 1 && !result.datagrams)
                result = writer.write(f, 77, seq);
            check(result.complete, "frame send");
            auto ref = send_frame_fragments(f, 77, seq, [&](auto header, auto payload) {
                const auto size = header.size() + payload.size();
                check(read() == int(size), "datagram size");
                check(std::equal(header.begin(), header.end(), packet.begin()), "header");
                check(std::equal(payload.begin(), payload.end(), packet.begin()+header.size()), "payload");
                return size;
            });
            check(ref.datagrams == result.datagrams && ref.bytes == result.bytes, "send accounting");
            const char control[] = "UVH1";
            check(send(tx, control, 4, 0) == 4 && read() == 4 &&
                  !std::memcmp(packet.data(), control, 4), "control datagram changed");
        }
    }
    closesocket(rx);
    closesocket(tx);
    std::cout << "Requested " << requested << ", active " << writer.batch_size()
              << ": fragment boundaries, headers, pixels and control datagrams passed\n";
}
} // namespace

int main() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2,2), &data)) return 1;
    try {
        exercise(1);
        exercise(8);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        WSACleanup();
        return 1;
    }
    WSACleanup();
}
