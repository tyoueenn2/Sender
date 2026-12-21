# FrameSender wire protocol

## LAN Receiver discovery

The GUI's **Find Receiver** uses a separate ephemeral UDP socket to send `UVDQ`
queries to LAN broadcast addresses and loopback on UDP **39570**. This does not
start capture or claim the video session. Replies identify the video service port;
the normal connected socket below is opened only after **Start sending**.

All discovery integers use network byte order. The 16-byte query contains `UVDQ`
at offset 0, version 1 at offset 4, three zero bytes at offset 5, and a random
nonzero 64-bit nonce at offset 8. The 24-byte reply contains `UVDA` at offset 0,
version 1 at offset 4, zero at offset 5, the video port (two bytes) at offset 6,
the echoed nonce at offset 8, the bound IPv4 address at offset 16 (zero means use
the reply's source address), and four reserved zero bytes at offset 20.

Searches retry every 300 ms for 1600 ms. Wrong nonces, versions, lengths,
reserved fields and zero video ports are rejected. Duplicate endpoints are
merged and at most 32 results are shown. Discovery runs on the local IPv4 LAN;
manual addressing supports networks that block broadcasts.

## Connected video transport

All integers use network byte order. Every message occupies one UDP datagram. FrameSender connects one UDP socket to the configured Receiver endpoint, so heartbeat, frame, clock, and resolution traffic share one stable source IP and port. The protocol is unauthenticated and intended for a trusted wired LAN.

## Sender heartbeat: UVH1

Sent approximately every 50 ms, independently of desktop capture:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UVH1` |
| 4 | 4 | Reserved, zero |
| 8 | 8 | Nonzero random sender session |

Receiver binds sender ownership to the source endpoint and session.

## Raw frame fragment: UVF1

Each fragment contains a 48-byte header followed by up to 1352 bytes of uncompressed pixel data:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UVF1` |
| 4 | 1 | Version 1 |
| 5 | 1 | 1 RGB24, 2 BGRA32 (default), 3 RGB565, 4 JPEG 98 |
| 6 | 2 | Header length 48 |
| 8 | 8 | Sender session |
| 16 | 4 | Frame sequence modulo 2³² |
| 20 | 8 | Sender monotonic capture time in nanoseconds |
| 28 | 2 | Crop width |
| 30 | 2 | Crop height |
| 32 | 4 | Complete encoded frame length |
| 36 | 2 | Zero-based fragment index |
| 38 | 2 | Fragment count |
| 40 | 4 | Payload byte offset |
| 44 | 2 | Fragment stride, 1352 |
| 46 | 2 | Reserved, zero |
| 48 | variable | Tightly packed pixel bytes |

For formats 1 and 2, rows run top-to-bottom with bytes ordered B, G, R, A for BGRA32 or R, G, B for RGB24. Width and height are each 1–1024. The total byte length is width × height × bytes per pixel (4 for BGRA32 and 3 for RGB24), fragment count is `ceil(total / 1352)`, and the last fragment carries only the remaining bytes. There is no retransmission: fresh frames take priority over incomplete old frames.

## Clock synchronization: UVC1 and UVS1

Receiver sends:

`UVC1 | reserved:u32=0 | session:u64 | t0:u64`

FrameSender records `t1` immediately after receipt and `t2` immediately before replying:

`UVS1 | reserved:u32=0 | session:u64 | echoed_t0:u64 | t1:u64 | t2:u64`

All timestamps use the same QueryPerformanceCounter-derived monotonic nanosecond clock as UVF1 capture timestamps.

## Receiver resolution request: UVN1

Receiver sends this 24-byte request after a sender heartbeat and successful model
initialization, whenever the active input size changes, and every 250 ms while the
sender's heartbeat lease is fresh. It keeps requesting the previous size during a
model replacement and after a failed replacement. Color-only mode uses Receiver's
configured capture size.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | ASCII `UVN1` |
| 4 | 1 | Version 1 |
| 5 | 1 | Requested format 2, BGRA32 |
| 6 | 2 | Reserved, zero |
| 8 | 8 | Sender session |
| 16 | 2 | Requested crop width |
| 18 | 2 | Requested crop height |
| 20 | 4 | Reserved, zero |

FrameSender follows UVN1 by default and waits for its first valid request before
sending frames. It requires a matching nonzero session, version 1, BGRA32 format 2,
zero reserved fields, and dimensions in 1–1024. Invalid requests are ignored. A
valid crop larger than the selected display stops sending with a clear error.
Applying UVN1 changes the exact crop dimensions between frames and never scales
pixels. The following UVF1 frames carry the applied width, height, and format; no
separate acknowledgement is needed. Periodic requests recover from UDP loss.

`--no-sync-resolution` ignores UVN1 and uses the manual dimensions. Older senders
may also ignore UVN1; Receiver continues to accept their valid RGB24/BGRA32 frames
at the sender's chosen dimensions.

## Live video FPS requests

Receiver sends `UVT1` and FrameSender echoes the accepted request as `UVA1`.
Both packets are 32 bytes in network byte order with version 1 at offset 4,
three reserved zero bytes, the Sender session at offset 8 (eight bytes), a
nonzero request revision at offset 16 (eight bytes), the FPS cap at offset 24
(two bytes), and six reserved zero bytes. Caps from 1 through 1000 override
the local pacing for the current session. Zero selects the configured rate.

Receiver renews the request every 250 ms. FrameSender restores its configured
rate after 1.5 seconds without a valid renewal and ignores older revisions
while a request is active. The connected video endpoint and Sender session
remain the same during tuning. Pixel format and crop selection continue to
use their own settings. Older Sender builds ignore these messages.

## Cursor feedback: UVP1 and UVG1

Receiver may request cursor feedback using `UVP1 | version:u8=1 | reserved:3=0 |
sender_session:u64 | token:u64` (24 bytes). Session and token must be nonzero.
FrameSender replies on its connected control socket independently of desktop
presents or crop/model readiness. It samples documented Windows cursor APIs in
physical desktop pixels with per-monitor DPI awareness.

`UVG1` is 112 bytes, in network byte order:

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 4 | ASCII `UVG1` |
| 4 | 1 | Version 1 |
| 5 | 1 | Flags: valid cursor = 1, visible = 2, associated frame available = 4 |
| 6 | 2 | Reserved, zero |
| 8 | 8 | Sender session |
| 16 | 8 | Echoed request token |
| 24 | 8 | Cursor sample time, Sender monotonic nanoseconds |
| 32 | 4 | Cursor sample sequence modulo 2^32 |
| 36 | 4 | Nonzero display/crop geometry generation |
| 40 | 8 | Signed cursor X and Y, two i32 values |
| 48 | 16 | Output left, top, width, height, four i32 values |
| 64 | 16 | Crop left, top, width, height, four i32 values |
| 80 | 4 | Associated fully submitted UVF1 frame sequence |
| 84 | 4 | Reserved, zero |
| 88 | 8 | Associated frame capture timestamp |
| 96 | 8 | Display identity fingerprint |
| 104 | 8 | Reserved, zero |

Crop origin uses physical virtual-desktop coordinates and belongs to the exact
associated frame. Negative display origins are valid. The frame flag is clear
until a frame has been submitted completely; cursor position can still be valid.
A geometry change advances the generation. Receiver checks the owned source,
Sender session, echoed recently issued token, sequence and freshness before using
feedback. Older Senders ignore UVP1; view calibration and manual view verification remain available.
Cursor feedback is used for geometric measurement, not physical-input telemetry.

## Optional Receiver shortcuts (UVK1)

The paired desktop GUIs use a separate IPv4 UDP control socket, default port
39571 on Receiver. This does not replace or alter frame video, discovery,
clock synchronization, or crop negotiation. Both apps must opt in; discovery
does not authenticate a peer. A 256-bit pairing key is generated from the
operating system's random source and copied privately by the user, not sent on
the network. The session key is not saved to disk.

Each datagram is 72 bytes: `UVK1`, one byte each for type, named action and
outcome, one zero byte, three big-endian 64-bit integers (client ID, Receiver
challenge, sequence), one byte of state flags, one byte for the configured
next-model binding (zero if unavailable), six zero bytes, then a 32-byte
HMAC-SHA256 tag over the preceding 40 bytes. Binding metadata is not a
stream of keyboard input. There are no arbitrary commands or pointer data.

A keyed Hello receives a fresh Receiver challenge. Only a correctly signed
Ping from the same endpoint can confirm it. Receiver accepts increasing
request sequences and caches only its latest result for identical retries;
duplicate or older requests never repeat an action or extend the lease. Other
commands must be within 220 ms of a fresh accepted request, except Disarm
and Goodbye, which remain available for the current lease. An authenticated
650 ms lease expires when traffic stops, and a fresh challenge is required.
A client times out commands at 220 ms and stops renewing an unconfirmed
command's lease; a late ACK cannot change the result. Replies identify the
specific request and report whether Receiver applied or blocked it.

### Optional compressed frames

The 48-byte UVF1 header and UVN1 crop request stay unchanged. A capable Receiver
also sends a 16-byte UVT1 datagram alongside UVN1 roughly every 250 ms.
Bytes 0–3 are ASCII UVT1, byte 4 is 1, byte 5 is 3 (bits 0 and 1 together),
bytes 6–7 are zero and bytes 8–15 are the current big-endian session ID.
Only this exact advertisement on the connected control endpoint enables extended
transmission for one second. Unrecognized or missing capabilities leave the
Sender on BGRA for either extended selection. Raw selections never change.

- Format 3 is RGB565, two bytes per pixel, little-endian, red in bits 15–11,
  green in 10–5, blue in 4–0. Expand with zero low bits.
- Format 4 is one complete baseline 8-bit JPEG per frame, 4:2:0, Sender quality 98.
  The encoded byte count must be at most 4 MiB. Receiver checks declared dimensions,
  sampling, JPEG boundaries and decoder status. Bad frames do not replace good frames.
- Fragment lengths and counts use encoded bytes. Capture size and timestamp
  describe the original crop. Both formats decode to RGB24 before publication.

## Independent SUA1 audio stream

Opt-in UDP 39572 uses little-endian packets with a 40-byte header. Bytes 0–3 are SUA1, byte 4 is type (1 PCM, 2 ping, 3 pong), byte 5 is a discontinuity flag and bytes 6–7 are zero. A 64-bit session ID at 8 and 32-bit sequence at 16 precede four reserved zero bytes. Two 64-bit monotonic microsecond timestamps at 24 and 32 carry first sample time and transmit time. PCM payload is 240 mono int16 samples at 48 kHz. Control messages contain the header only. Receiver sets the first timestamp to its probe time and Sender echoes that timestamp with its own response time in the second field. No changes to video transport are required.

## Live transport optimization

On receipt of the 16-byte UVT1 extended-format advertisement, a compatible
Sender returns the same 16 bytes with magic UVFA. Receiver checks the session
and endpoint before enabling the format sweep. The 32-byte UVT1 request and
UVA1 acknowledgment use version 2 at byte 4 and UVF1 format 1–4 at byte 5
for a temporary format override. Other fields, revisions and lease timing
match version 1. Version 1 always clears the format override. FPS zero
uses the local cap even during a format trial. Lease expiry restores both
local settings. Older peers retain the original FPS-only workflow.

GPU capture tracks strict admissions every half second. If fresh input can sustain the cap but strict pacing delivers under 90%, it uses an average cap with a 60% minimum gap. Strict pacing resumes at 97% or when source arrivals fall below the cap. Set FRAME_SENDER_STRICT_PACING=1 to disable adaptation.

The activity log estimates wire load from actual outgoing datagrams, including IPv4 and Ethernet overhead. It warns at 95% of an assumed 1,000 Mbit/s. Set FRAME_SENDER_LINK_MBPS to your link speed to change this reference.
