# FrameSender

Standalone Windows software for sending an exact, uncompressed center crop of a desktop display to the UDP Vision Receiver on another PC.

FrameSender offers three documented Windows capture methods: DXGI Desktop Duplication (the default), Windows Graphics Capture, and GDI BitBlt. Each sends an unscaled center crop as raw BGRA8 UVF1 UDP fragments by default. CUDA is not required. DXGI and WGC copy only the crop into a CPU-readable GPU staging texture; GDI copies the crop into a top-down bitmap.

FrameSender does not inject into another process or attempt to bypass protected-content, capture-blocking, or anti-cheat mechanisms. Content masked by Windows remains masked.

## Desktop app

Double-click **`frame_sender_gui.exe`** in the extracted Windows package. The GUI
uses native Windows controls and the same capture engine as the command-line app;
it requires no browser, web server, or additional GUI framework.

1. Click **Find Receiver** to discover Receiver apps on your LAN. A single match
   fills the IPv4 address and video UDP port automatically; for several matches,
   choose an address from the dropdown. You can also enter the address and port.
2. Choose a display and capture method. A description appears below the method.
3. Leave **Follow Receiver's crop automatically** checked, or uncheck it and enter
   an exact crop width and height (1–1024 pixels each).
4. Choose **BGRA**, **RGB24**, **RGB565** or **JPEG 98** and optionally set a maximum FPS. Zero uses
   available DXGI/WGC frames, or 60 FPS polling for GDI.
5. Click **Start sending**. Automatic crop waits for Receiver's crop size.
   Both crop modes wait for the first frame to be sent. **Frames sent locally**
   means the local UDP socket accepted all fragments of at least one frame.
   With an updated Receiver, the live status also shows its video and detection
   FPS, input size, timing, mouse readiness, and incomplete or stale frames.
   Activity shows Sender capture statistics and errors. Click **Stop** to end
   the session.

The window stays responsive while sending. Closing it stops the active session
and releases capture and networking resources. **Refresh** reloads the display
list while stopped. After submitting a complete frame, the app remembers the
destination, display, capture method, crop mode, pixel format and FPS for the
next launch. Choose **Start sending** to reconnect. Receiver's live tuning can
temporarily change the send cap over the video connection. The separate
`frame_sender.exe` retains all CLI options below.

Discovery needs an updated Receiver running with the UDP video source selected.
Its window can be open with the session stopped. Allow inbound UDP **39570** on
the Receiver PC in addition to its video port. Discovery searches the local IPv4
LAN for about two seconds; routers, guest Wi-Fi isolation, or a firewall can block
broadcasts. Manual addressing remains available. Start the Receiver session and
click **Start sending** after choosing the device. Receiver's `sender_ip` in
`user-settings/setup.json` must still identify this sending PC.
**Receiver found** confirms discovery only, not that a video session is active.

## Requirements

- Windows 10 or Windows 11 x64.
- Visual Studio 2022 with **Desktop development with C++** and Windows SDK 10.0.19041 or newer (including C++/WinRT headers).
- CMake 3.24 or newer.
- A wired LAN. 2.5 GbE or faster is recommended for crops larger than 320×320 at high refresh rates.
- DXGI requires an unrotated display. WGC and GDI use the display's physical desktop orientation.
- WGC requires Windows 10 version 2004 or newer and system support for Windows Graphics Capture.

## Build

Open a Developer PowerShell in this directory:

```powershell
.\build.ps1
```

Equivalent manual commands:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release --target frame_sender frame_sender_gui
```

The executables are written to `build\Release\frame_sender_gui.exe` (desktop app)
and `build\Release\frame_sender.exe` (CLI). The ZIP package includes both.

The GitHub Actions workflow builds Windows Release and Debug, checks CLI and GUI initialization, validates shared settings, and runs the resolution/cursor protocol checks. Portable protocol checks also run on Linux in both configurations. Release builds upload a ZIP artifact, and each job retains diagnostics.

To create a standalone ZIP containing the executable and README:

```powershell
.\package.ps1
```

## Run

### Capture methods

Choose a method with `--capture dxgi`, `--capture wgc`, or `--capture gdi`.
Omitting the option keeps DXGI. Methods are selected explicitly; a failed method
reports an error instead of silently changing capture behavior.

| Method | Description | Behavior and limitations |
|---|---|---|
| `dxgi` (default) | DXGI Desktop Duplication reads the composed desktop through Direct3D 11 and copies just the center crop to staging memory. | Suited to high-refresh desktop capture. Sends new desktop presentations and preserves their QPC timestamp. Rejects rotated duplication surfaces. Hardware cursor shapes are not added to the image. |
| `wgc` | Windows Graphics Capture creates a system-managed monitor capture session, using a two-frame GPU pool and the same crop readback as DXGI. | Requires Windows 10 2004+; excludes the cursor and retains Windows' capture border. Sends available frames with system timestamps capped at acquisition time. Windows or display policy can deny capture. BGRA8 capture of HDR content can differ from DXGI; use SDR for consistent color comparisons. |
| `gdi` | GDI `BitBlt` copies the visible center crop, including layered windows, into a CPU-readable 32-bit top-down bitmap. | Compatibility option with higher CPU overhead and possible missing hardware overlays or exclusive fullscreen content. Takes repeated snapshots, including on a static desktop, at 60 FPS by default or the requested `--fps` rate. Timestamps mark the start of the copy, and the undefined bitmap alpha byte is set to 255. |

All methods use Windows APIs from FrameSender's own process, with no injection,
hooks, drivers, or changes to the captured application. Protected, excluded, or
unavailable content can remain black or absent. Choosing another method does not
grant access to protected content. Cursor position remains available separately
through the existing Receiver calibration protocol. Each method uses the same
`--output` indices, exact crop dimensions, resolution sync, and UDP framing.

List the methods and their descriptions without opening capture or networking:

```powershell
.\build\Release\frame_sender.exe --list-capture-methods
```

Use WGC with Receiver's automatic crop selection:

```powershell
.\build\Release\frame_sender.exe --host 192.168.1.10 --capture wgc --output 0
```

Use GDI for a fixed 320×320 crop at up to 30 snapshots per second:

```powershell
.\build\Release\frame_sender.exe --host 192.168.1.10 --capture gdi --output 0 --no-sync-resolution --size 320 --fps 30
```

The implementations follow Microsoft's [Windows Graphics Capture documentation](https://learn.microsoft.com/en-us/windows/uwp/audio-video-camera/screen-capture), [BitBlt API](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-bitblt), and [CreateDIBSection API](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-createdibsection).

### Display and crop selection

List available displays:

```powershell
.\build\Release\frame_sender.exe --list-outputs
```

Send a center crop matching Receiver's active model automatically:

```powershell
.\build\Release\frame_sender.exe --host 192.168.1.10 --output 0
```

FrameSender waits for Receiver to finish loading its model before sending pixels.
WGC starts its capture session when the first crop is ready, avoiding queued
startup frames while Receiver loads.
Changing the model or input size in Receiver updates the crop while both programs
keep running. In color-only mode it follows Receiver's **Capture size** setting.
The crop stays unscaled. The selected transport controls pixel encoding.

For a fixed 320×320 crop, or a Receiver build without resolution requests:

```powershell
.\build\Release\frame_sender.exe --host 192.168.1.10 --output 0 --no-sync-resolution --size 320
```

Useful options:

| Option | Meaning |
|---|---|
| `--sync-resolution` | Follow Receiver's session-bound UVN1 size request; enabled by default |
| `--no-sync-resolution` | Use manual dimensions; also supports older Receivers |
| `--size N` | Manual square center crop, 1–1024 pixels; default 320 |
| `--width N --height N` | Manual rectangular center crop |
| `--capture METHOD` | `dxgi` (default), `wgc`, or `gdi`; see the descriptions above |
| `--list-capture-methods` | Print capture methods and descriptions without starting capture |
| `--fps N` | Maximum average send rate from 1e-9 to 1000 FPS. Zero sends available DXGI/WGC frames, while GDI polls at 60 FPS. |
| `--output N` | Display index reported by `--list-outputs` |
| `--port N` | Receiver UDP frame port; default 5000 |
| `--pixel-format FORMAT` | Send `bgra` (default), `rgb24`, `rgb565` or `jpeg98` |
| `--send-buffer-mib N` | UDP queue size, 1–16 MiB; default 2 |
| `--self-test` | Verify UVF1 wire encoding without opening capture or networking |
| `--version` | Print the FrameSender version |

Receiver must allow inbound UDP on the selected frame port and configure **Sender IPv4** to this PC's wired-LAN address.

## Latency behavior

- DXGI uses its presentation timestamp, WGC uses its system-relative frame timestamp capped at acquisition time, and GDI uses the copy-start timestamp. WGC's compositor can predict a future presentation; the cap prevents negative capture latency. All timestamps are expressed in monotonic nanoseconds for Receiver's clock synchronization.
- Capped DXGI and WGC streams keep a running frame deadline. After a late
  arrival, the next gap may shorten by up to 1 ms or one eighth of the
  interval, whichever is smaller. The average cap still applies. A full missed
  interval or a failed send clears the timing credit. No frames are queued.
- Capture and packetization favor the newest desktop image. The FPS cap and
  socket recovery checks run before the GPU crop readback or GDI copy.
- DXGI and WGC send tightly packed BGRA crops directly from the mapped D3D11
  staging texture during synchronous UDP submission. Padded rows and RGB24
  still use the CPU buffer. Both paths release the source capture frame before sending.
- Windows Graphics Capture wakes on a frame notification. It drains at most
  two frames per acquisition and keeps the newest one.
- Opt in to `--pixel-format rgb24` for 25% fewer pixel bytes. It preserves
  RGB channel values and drops alpha during readback. Compatible x64 CPUs
  pack 16 pixels at a time. Other processors use the scalar conversion.
- Sender probes [Windows UDP segmentation](https://learn.microsoft.com/en-us/windows/win32/winsock/ipproto-udp-socket-options)
  and submits up to eight fragments of one frame per Winsock call. The wire
  format and packet sizes are unchanged. Activity shows the batch size.
  Unsupported systems use individual datagrams. Set the environment variable
  FRAME_SENDER_SINGLE_PACKET=1 before launch to compare the original path.
- Heartbeats and clock synchronization use an independent control thread.
- UDP datagrams stay at or below 1400 bytes to avoid IPv4 fragmentation with a normal 1500-byte MTU.
- A full socket never blocks capture behind stale pixels. The partial frame is abandoned and a short drain interval allows a later fresh frame to complete.
- `--sync-resolution` changes the exact crop dimensions; it never scales an image.
- A requested crop larger than the selected display reports an error. Choose a
  smaller Receiver input size or a larger display.

Raw BGRA payload rates before protocol and Ethernet overhead:

| Crop | 120 FPS | 240 FPS |
|---:|---:|---:|
| 160×160 | 98 Mbit/s | 197 Mbit/s |
| 320×320 | 393 Mbit/s | 786 Mbit/s |
| 640×640 | 1.57 Gbit/s | 3.15 Gbit/s |

If the requested rate exceeds the physical link, set `--fps` to a sustainable value. Successful UDP submission does not prove delivery; use Receiver's completed-frame and latency metrics for deployment measurements.

## Receiver compatibility

FrameSender uses these existing Receiver protocols:

- `UVH1`: sender ownership heartbeat every 50 ms.
- `UVC1` / `UVS1`: monotonic clock synchronization.
- `UVF1`: raw BGRA frame fragments.
- `UVN1`: Receiver-requested center-crop dimensions, followed by default.

Receiver repeats UVN1 requests every 250 ms and immediately after the active input
size changes. Requests are bound to the sender's current session and connected
Receiver endpoint. Malformed requests, unsupported formats, and stale sessions
are ignored. Unknown control datagrams are ignored.

Both programs need builds with UVN1 support for automatic sizing. If the sender
keeps waiting, start Receiver's UDP session and check its **Sender IPv4**, UDP port,
and firewall rules. Use `--no-sync-resolution` with Receiver builds that predate
UVN1. Manual senders continue to work with the updated Receiver.

The complete byte layouts are documented in [docs/PROTOCOL.md](docs/PROTOCOL.md).

Portable UVN1 tests can also run without Windows capture:

```bash
cmake -S . -B build/protocol-tests -DFRAME_SENDER_TESTS_ONLY=ON
cmake --build build/protocol-tests
ctest --test-dir build/protocol-tests --output-on-failure
```

## Current validation boundary

CI builds all three capture implementations in Windows Release and Debug and tests method selection, CLI validation, exact crop geometry, and the existing wire protocols. Portable geometry and protocol tests also run on Linux. These checks do not exercise an interactive desktop. Verify exact crop pixels for each method, display-mode recovery, sustained throughput, packet loss, and capture-to-reassembly latency on the deployment PCs before relying on production measurements.

## Receiver calibration feedback

Updated Receiver builds can request `UVP1`/`UVG1` cursor feedback for automatic
desktop calibration and verification of move/click/return actions. FrameSender
reports cursor position, visibility, physical display/crop geometry and an
associated frame sequence. It does not move the mouse. Feedback continues on a
static desktop and before the first crop request. No additional command-line
option is required. See [the protocol](docs/PROTOCOL.md).

## Continuous integration

`Sender CI` requires the Windows x64 Debug and Release builds plus the portable
Linux checks. Tests exercise the same settings parser as the GUI and CLI,
assert CLI exit codes and diagnostics, and verify that a short or failed UDP
fragment aborts the current frame and allows the next one to be sent. Notification
tests cover both a frame arriving and a capture source closing. Actions retains
JUnit results and CTest logs on failure.

Validate real DXGI, Windows Graphics Capture, and GDI sessions on Windows 10/11
with an interactive desktop. Check display resize and removal, capture permissions,
stop and restart, and a complete stream to Receiver during disconnects and packet loss.

## Use Receiver shortcuts from the Sender PC

Open **Keyboard shortcuts** in Receiver and choose **Pair a Sender for shortcuts**.
Copy the pairing key privately. In the Windows FrameSender GUI, check the
Receiver IPv4 address, paste the key, and turn on **Enable Receiver shortcuts**. Select **Test shortcuts** and wait for Receiver's acknowledgement. It
works independently of **Start sending**. Both apps must support the feature;
older builds can still stream video normally.

Click **Hotkeys** to customize this PC, even before pairing. Pick modifiers
and a key or choose **Off**. Save to apply. **Restore defaults** fills the
editor and **Cancel** discards edits. Duplicate combinations disable Save until
you resolve the conflict. Close the editor before starting a new stream so
you can check the destination. **Stop** remains available during editing.
Settings live in
%LOCALAPPDATA%/FrameSender/hotkeys.txt. Receiver has a separate editor under
**App settings → Keyboard shortcuts**. Check Activity for shortcuts Windows
could not register. Select another combination and save to retry.

| Default shortcut | Action |
| --- | --- |
| Ctrl+Alt+A | Enable assistance, if Receiver is ready |
| Ctrl+Alt+F10 | Disarm |
| Ctrl+Alt+V / H | Show / hide Receiver's preview |
| Ctrl+Alt+C | Capture or replay according to Receiver settings |
| Ctrl+Alt+U | Show Receiver status |
| Ctrl+Alt+Q / E | Previous / next Receiver settings page |
| Ctrl+Alt+backslash | Next model, if enabled in Receiver |

Use **left Alt** rather than AltGr. Windows shortcuts work when the window is
not in focus. Sender tells you if Windows could not register a key combination.
On Linux, Receiver's local shortcuts require focus, but a paired Windows Sender
can still send them. Receiver reports when a command was applied, blocked,
or not confirmed. Confirmation describes Receiver's application state, not
physical device delivery. Turning the feature off or losing the authenticated
link disarms a session that Sender armed; reconnecting does not arm it again.

Pairing keys are not saved to disk. Pair again after closing Receiver. Do not
post or share the key with others. The Receiver PC may need to allow inbound
UDP 39571 on its private network. Video ports and discovery stay unchanged.

## Optional video transport

BGRA remains the default. Choose RGB565 or JPEG 98 in FrameSender or use
`--pixel-format rgb565` or `--pixel-format jpeg98`. Receiver accepts both automatically.
Upgrade Receiver first. With an older peer Sender uses BGRA until it receives
the session capability. Both options are lossy. Check color masks and model
accuracy with your actual images.

The native builds fetch pinned libjpeg-turbo 3.1.3 and link it statically.
Install NASM on x86 for SIMD acceleration. To build offline, set
`-DUVF_TURBO_SOURCE=/path/to/libjpeg-turbo-3.1.3` to an extracted source tree.
This software is based in part on the work of the Independent JPEG Group.
See [libjpeg-turbo notices](docs/libjpeg-turbo-LICENSE.md).

### Benchmark this PC

Double-click **Benchmark.cmd** for guided setup, or use PowerShell from the extracted directory. Set Mbps to your link speed and FPS to
your intended frame rate. No settings change automatically.

```powershell
.\frame_sender.exe --benchmark --size 640 --mbps 1000 --fps 120 --frames 200
.\transport_benchmark.exe --desktop --size 640 --mbps 2500 --fps 240 --frames 200 --csv trial.csv
```

Both commands exercise real Winsock loopback. The default source is synthetic.
`--desktop` reads the primary display's center square via GDI into memory only.
Use a representative moving scene. No image is saved or sent off the PC.
Alternatively `--input frames.bgra` reads tightly packed square BGRA frames.
Use a new CSV name for every run. The benchmark shares each crop across all
four formats in randomized order after five warm-ups. Timings exclude capture,
inference and device output. The final packet column includes decoding.

The CLI uses a local decoder. Configure Sender with
`-DUVF_RECEIVER_SOURCE=/path/to/Receiver` to build the standalone
transport_benchmark executable with the production Receiver reassembler.
The estimate adds ideal untagged IPv4 serialization to local UDP time. The
lowest P95 wins among formats without drops whose P95 wire time is under
both 20 ms and one frame period and whose encode and final packet P95 each
fit a period. Exit 2 means none qualified. This is a screening estimate.
Packets can overlap on real links and the other PC can decode at a different
speed. Repeat under typical load and confirm on the actual two machines.
A build without C++/WinRT supports DXGI and GDI only.

## Optional Spike Tracker audio

The **Send all playback audio** checkbox and CLI `--audio` option are off by default. With this enabled Sender streams the entire default Windows playback mix, including calls, to the same Receiver IPv4 address on UDP 39572. Use only on a trusted private LAN. Audio is unencrypted and continues until Sender stops even if the HUD closes. Open Session → Spike Tracker in Receiver and verify the Sender IP. This stream needs no microphone or audio playback on Receiver. MinGW builds support DXGI and GDI only. Use the Windows SDK build for WGC.
