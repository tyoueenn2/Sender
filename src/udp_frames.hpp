#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include "frame_wire.hpp"
#include <string>

namespace frame_sender {

inline bool transient_socket_error(int error) {
    return error == WSAEWOULDBLOCK || error == WSAENOBUFS || error == WSAECONNRESET ||
           error == WSAENETUNREACH || error == WSAEHOSTUNREACH;
}

// A batch contains only fragments of one ready frame. No queue or timer is involved.
class UdpFrameWriter {
    SOCKET socket_;
    static constexpr unsigned max_batch = 8;
    unsigned batch_ = 1;

    size_t submit(WSABUF* buffers, DWORD count) {
        DWORD sent = 0;
        if (WSASend(socket_, buffers, count, &sent, 0, nullptr, nullptr) != SOCKET_ERROR)
            return sent;
        const int error = WSAGetLastError();
        if (count > 2 && (error == WSAEINVAL || error == WSAEMSGSIZE || error == WSAEOPNOTSUPP ||
                          error == WSAENOPROTOOPT)) {
            // Some providers accept the option but reject a segmented send.
            // Abandon this frame, never replay already submitted fragments.
            batch_ = 1;
            return 0;
        }
        if (transient_socket_error(error)) return 0;
        throw std::runtime_error("UDP frame send failed with Winsock error " + std::to_string(error));
    }

  public:
    explicit UdpFrameWriter(SOCKET socket, unsigned requested = max_batch) : socket_(socket) {
        if (requested <= 1) return;
#ifdef UDP_SEND_MSG_SIZE
        constexpr int segment_option = UDP_SEND_MSG_SIZE;
#else
        constexpr int segment_option = 2; // ws2ipdef.h, Windows 10 2004+. Runtime probe below.
#endif
        const DWORD segment = DWORD(frame_header_size + frame_stride);
        if (setsockopt(socket_, IPPROTO_UDP, segment_option, reinterpret_cast<const char*>(&segment),
                       sizeof(segment)) == 0)
            batch_ = std::min(requested, max_batch);
    }
    unsigned batch_size() const { return batch_; }

    SendResult write(const CapturedFrame& frame, uint64_t session, uint32_t sequence) {
        if (batch_ == 1) {
            return send_frame_fragments(frame, session, sequence, [&](auto header, auto payload) {
                WSABUF parts[2] = {
                    {ULONG(header.size()), reinterpret_cast<char*>(const_cast<uint8_t*>(header.data()))},
                    {ULONG(payload.size()), reinterpret_cast<char*>(const_cast<uint8_t*>(payload.data()))}};
                return submit(parts, 2);
            });
        }
        const auto count = fragment_count(frame, session);
        if (!count) return {};
        std::array<std::array<uint8_t, frame_header_size>, max_batch> headers;
        WSABUF parts[2 * max_batch];
        SendResult result;
        for (unsigned first = 0; first < count; first += batch_) {
            const unsigned n = std::min(batch_, count - first);
            size_t bytes = 0;
            for (unsigned j = 0; j < n; ++j) {
                const auto index = uint16_t(first + j);
                const auto offset = uint32_t(index) * frame_stride;
                const auto size = std::min<size_t>(frame_stride, frame.pixels.size() - offset);
                headers[j] = encode_frame_header(frame, session, sequence, index, count, offset);
                parts[2*j] = {ULONG(frame_header_size), reinterpret_cast<char*>(headers[j].data())};
                parts[2*j+1] = {ULONG(size), reinterpret_cast<char*>(const_cast<uint8_t*>(frame.pixels.data()+offset))};
                bytes += frame_header_size + size;
            }
            if (submit(parts, n * 2) != bytes) return result;
            result.datagrams += n;
            result.bytes += bytes;
        }
        result.complete = true;
        return result;
    }
};
} // namespace frame_sender
