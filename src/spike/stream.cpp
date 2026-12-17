#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include "wasapi.h"
#include "wire.h"
#include <iostream>
namespace frame_sender {
void stream_audio(std::stop_token stop, std::string ip, uint64_t session) {
    using namespace spike_wire;
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    if (InetPtonA(AF_INET, ip.c_str(), &dest.sin_addr) != 1 || !dest.sin_addr.s_addr ||
        ntohl(dest.sin_addr.s_addr) >= 0xe0000000u) {
        cerr << "Audio requires a unicast Receiver IPv4 address.\n";
        return;
    }
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    u_long nonblocking = 1;
    if (sock == INVALID_SOCKET || connect(sock, (sockaddr *)&dest, sizeof dest) != 0 ||
        ioctlsocket(sock, FIONBIO, &nonblocking)) {
        cerr << "Could not open audio stream.\n";
        if (sock != INVALID_SOCKET)
            closesocket(sock);
        return;
    }
    Capture cap;
    std::jthread capture([&] { cap.run(); });
    Packet out;
    out.session = session;
    Block block;
    bool online = false;
    while (!stop.stop_requested()) {
        if (cap.online != online) {
            online = cap.online;
            cout << (online ? "Sending default playback audio on UDP 39572.\n"
                            : "Audio device unavailable. Retrying.\n");
        }
        Packet request;
        if (request.valid(recv(sock, (char *)&request, sizeof request, 0), ping) &&
            request.session == session) {
            request.kind = pong;
            request.remote = uint64_t(clockSec() * 1e6);
            send(sock, (char *)&request, header, 0);
        }
        if (!cap.ready.try_acquire_for(chrono::milliseconds(10)) || !cap.ring.pop(block))
            continue;
        out.sequence++;
        out.gap = cap.gap.exchange(false);
        out.encode(block, clockSec());
        if (send(sock, (char *)&out, sizeof out, 0) != sizeof out)
            cap.gap = true;
    }
    cap.quit = true;
    closesocket(sock);
}
} // namespace frame_sender
