<div align="center">

# FrameSender

**Real-time desktop capture and streaming for Receiver.**

[![Build](https://github.com/tyoueenn2/Sender/actions/workflows/windows-build.yml/badge.svg)](https://github.com/tyoueenn2/Sender/actions/workflows/windows-build.yml)
![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?logo=windows)
![C++](https://img.shields.io/badge/C++-20-00599C?logo=cplusplus)
![Platform](https://img.shields.io/badge/Platform-x64-555555)

[**Download**](https://github.com/tyoueenn2/Sender/actions/workflows/windows-build.yml) · [Getting Started](#getting-started) · [Receiver](https://github.com/tyoueenn2/Receiver) · [Report an Issue](https://github.com/tyoueenn2/Sender/issues)

</div>

## About

FrameSender is a lightweight Windows desktop capture application designed to stream a selected region of your display to [Receiver](https://github.com/tyoueenn2/Receiver) over a local network.

As part of Receiver's accessibility ecosystem, FrameSender enables dual-PC configurations where desktop capture runs on one computer and AI processing runs on another.

FrameSender automatically adapts to Receiver's active model resolution, supports multiple capture methods and video formats, and provides real-time connection and performance information.

No CUDA installation, dedicated capture card, or additional streaming software is required.

## Preview

![FrameSender showing Receiver discovery, display selection, automatic crop and streaming controls](docs/images/framesender.png)

Windows interface running under Wine. This example shows the default loopback address. For two PCs, select **Find Receiver** or enter the other computer’s IPv4 address.

## Features

### Desktop capture

- Real-time Windows desktop capture.
- Three selectable capture methods.
- Multi-monitor support.
- Exact center-region capture without image scaling.
- Automatic capture resolution synchronization.
- Custom square and rectangular capture dimensions.
- Configurable frame rate limits.

### Video streaming

- Low-latency UDP video transmission.
- Uncompressed and compressed video formats.
- Automatic transport capability negotiation.
- Frame timestamping and clock synchronization.
- Latest-frame prioritization.
- Built-in video transport benchmarking.

### Receiver integration

- Automatic Receiver discovery over the local network.
- Automatic resolution updates when switching models.
- Live Receiver performance and connection statistics.
- Remote keyboard shortcuts with session-based pairing.
- Cursor position feedback for movement calibration.
- Optional playback audio streaming for Spike Tracker.

### Interface and usability

- Native Windows desktop interface.
- Dedicated command-line application.
- Saved connection and capture preferences.
- Real-time capture and transmission statistics.
- Configurable keyboard shortcuts.
- Built-in connection diagnostics.

## How it works

FrameSender captures the center region of a selected display and transmits it directly to Receiver over your local network.

Receiver communicates its required capture dimensions to FrameSender, allowing the capture region to update automatically when changing models or input resolutions.

Only the requested region of the display is transmitted, reducing bandwidth requirements compared with streaming the entire desktop at the same pixel format and frame rate.

```text
┌─────────────────────┐          ┌─────────────────────┐
│     Gaming PC       │          │    Processing PC    │
│                     │          │                     │
│      Display        │          │      Receiver       │
│         │           │          │          │          │
│         ▼           │          │          ▼          │
│    FrameSender      │───LAN───▶│    AI Processing    │
│                     │          │                     │
│                     │◀─────────│  Resolution & Stats │
└─────────────────────┘          └─────────────────────┘
```

FrameSender handles capture and transmission. Receiver handles object detection, tracking, and mouse assistance.

## Compatibility

### System requirements

| Component | Requirement |
|---|---|
| Operating system | Windows 10 or Windows 11 |
| Architecture | 64-bit |
| Graphics | Direct3D 11 support for GPU capture |
| Network | Wired local network recommended |
| CUDA | Not required |
| Capture card | Not required |
| Companion application | [Receiver](https://github.com/tyoueenn2/Receiver) |

A 2.5 GbE or faster network connection is recommended for larger capture resolutions at high frame rates.

### Capture methods

FrameSender supports three Windows capture methods, allowing you to choose the most suitable option for your system.

| Method | Technology | Recommended for |
|---|---|---|
| **DXGI** | Desktop Duplication API | General use and high-refresh-rate displays |
| **WGC** | Windows Graphics Capture | Modern Windows capture environments |
| **GDI** | BitBlt | Compatibility and troubleshooting |

**DXGI** is the default capture method.

DXGI keeps the last center crop in the GPU staging texture. When Windows reports a complete set of changes outside that crop, FrameSender reads the same pixels without another GPU copy. Each accepted frame still gets its own presentation timestamp and sequence number. Motion inside the crop, skipped updates, size changes and uncertain change metadata trigger a fresh copy. This optimization does not reduce network bandwidth.

For an optional lower-latency DXGI readback, set `FRAME_SENDER_LOW_LATENCY=1` before launching the CLI or GUI. In PowerShell, run `$env:FRAME_SENDER_LOW_LATENCY = '1'` and then launch FrameSender from that shell. Set it to `'0'` and restart to restore the default.

This mode submits a changed crop immediately and checks for completion with a 1.8 ms polling budget. If the GPU is still busy, it waits for the same crop. It never adds a buffered frame. Polling costs CPU time and battery power, especially at high frame rates. Compare capture age, frame rate and CPU usage under your normal workload before keeping it enabled. Unchanged crops, WGC and GDI use their usual paths.

Windows Graphics Capture requires Windows 10 version 2004 or newer and a compatible build. Rotated displays require WGC or GDI.

FrameSender uses standard Windows capture APIs. Content excluded from capture by Windows or individual applications may appear blank or unavailable.

### Video formats

Choose a video format based on your network bandwidth, processing capabilities, and image quality requirements.

| Format | Color depth | Image quality | Bandwidth |
|---|---|---|---|
| **BGRA** | 32-bit | Lossless | Highest |
| **RGB24** | 24-bit | Lossless RGB | High |
| **RGB565** | 16-bit | Reduced color precision | Medium |
| **JPEG 98** | Variable | High-quality lossy compression | Content-dependent |

BGRA is the default format and provides the original captured pixel values.

RGB24 preserves RGB color information while removing the unused alpha channel. RGB565 and JPEG 98 reduce bandwidth at the cost of some image fidelity.

When using color-sensitive detection or AI models, verify performance with your selected format.

## Getting started

### 1. Download FrameSender

Download the latest successful Windows build from [GitHub Actions](https://github.com/tyoueenn2/Sender/actions/workflows/windows-build.yml).

1. Open a successful workflow run.
2. Locate the **Artifacts** section.
3. Download **FrameSender-windows-x64**.
4. Extract the downloaded archive and the package ZIP inside.

### 2. Configure Receiver

On the computer running Receiver, follow these steps.

1. Open **Setup**.
2. Select **Network video**.
3. Enter the IPv4 address of the computer running FrameSender.
4. Save the configuration and start the preview.

Ensure both computers are connected to the same local network.

### 3. Configure FrameSender

Launch **`frame_sender_gui.exe`** on the computer you want to capture.

1. Click **Find Receiver**.
2. Select the detected Receiver.
3. Choose the display you want to capture.
4. Select your preferred capture method.
5. Choose a video format.
6. Leave automatic resolution synchronization enabled.
7. Configure an optional frame rate limit.

### 4. Start streaming

Click **Start sending**.

FrameSender will establish communication with Receiver and begin transmitting frames once the requested capture dimensions are available.

Confirm that Receiver's preview displays the expected capture region and reports a live video connection.

Your connection and capture preferences are saved after successfully sending a complete frame.

## Recommended starting settings

The following settings provide a starting point for a typical wired network configuration.

| Setting | Recommended value |
|---|---|
| Capture method | DXGI |
| Video format | BGRA |
| Automatic resolution | Enabled |
| Capture display | Primary display |
| Maximum FPS | 120 FPS for an initial 320×320 test |
| Video port | 5000 |
| Playback audio | Disabled |

Adjust the frame rate and video format according to your network capacity and Receiver's processing performance.

## Network and performance

### Bandwidth requirements

Video bandwidth depends on the capture dimensions, pixel format, and frame rate.

The following estimates represent uncompressed BGRA video payloads before network and protocol overhead.

| Resolution | 60 FPS | 120 FPS | 240 FPS |
|---|---:|---:|---:|
| 160 × 160 | 49 Mbps | 98 Mbps | 197 Mbps |
| 224 × 224 | 96 Mbps | 193 Mbps | 385 Mbps |
| 320 × 320 | 197 Mbps | 393 Mbps | 786 Mbps |
| 416 × 416 | 332 Mbps | 665 Mbps | 1.33 Gbps |
| 512 × 512 | 503 Mbps | 1.01 Gbps | 2.01 Gbps |
| 640 × 640 | 786 Mbps | 1.57 Gbps | 3.15 Gbps |

To reduce network usage, lower the frame rate, select a smaller capture resolution, or choose a more bandwidth-efficient video format.

### Network ports

| Port | Protocol | Purpose |
|---|---|---|
| 5000 | UDP | Video transmission and synchronization |
| 39570 | UDP | Automatic Receiver discovery |
| 39571 | UDP | Remote keyboard shortcuts |
| 39572 | UDP | Optional playback audio streaming |

These are the default network ports. Allow the required inbound connections on the Receiver computer's private network firewall.

### Performance benchmarking

FrameSender includes a built-in benchmark utility to help compare video formats and estimate performance on your hardware.

Launch **Benchmark.cmd** and follow the instructions to configure your target resolution, network speed, and frame rate.

The benchmark compares available video formats using local test data. Verify the results with your actual two-computer configuration before settling on a format.

## Remote controls and audio

FrameSender can relay configured keyboard shortcuts to Receiver, allowing you to control supported functions from the capture computer.

To connect remote shortcuts, follow these steps.

1. Open **Keyboard shortcuts** in Receiver.
2. Select **Pair a Sender for shortcuts**.
3. Copy the generated pairing key into FrameSender.
4. Enable **Receiver shortcuts**.
5. Select **Test shortcuts** to verify the connection.

Pairing keys are temporary and must be renewed after restarting Receiver.

FrameSender can also transmit system playback audio to Receiver for optional features such as Spike Tracker.

> [!IMPORTANT]
> Playback audio streaming is disabled by default. Enabling it transmits the entire default Windows playback mix, including conversations, notifications, and other applications. Audio is unencrypted and continues until FrameSender stops, even if the Receiver HUD is closed. Use this feature only on a trusted private network.

## Command-line interface

FrameSender includes a standalone command-line application for advanced users and custom launch configurations.

### List available displays

```powershell
.\frame_sender.exe --list-outputs
```

### Start automatic capture

```powershell
.\frame_sender.exe --host 192.168.1.10 --output 0
```

### Set a fixed capture resolution

```powershell
.\frame_sender.exe --host 192.168.1.10 --output 0 --no-sync-resolution --size 320 --fps 120
```

Replace `192.168.1.10` with your Receiver computer's IPv4 address.

## Troubleshooting

| Problem | Suggested solution |
|---|---|
| Receiver cannot be discovered | Check firewall settings and ensure both computers are on the same local network. |
| Waiting for capture resolution | Start Receiver's network preview or live session and verify the configured sender address. |
| Black or missing image | Verify the selected display and Windows capture permissions. |
| Low video FPS | Check network bandwidth, capture method, and frame rate limits. |
| Incomplete frames | Reduce the transmission rate or select a lower-bandwidth video format. |
| Incorrect capture region | Verify display selection and automatic resolution settings. |
| Remote shortcuts unavailable | Pair FrameSender with Receiver again and verify the connection. |

## Companion applications

| Project | Description |
|---|---|
| [Receiver](https://github.com/tyoueenn2/Receiver) | AI-powered object detection, tracking, and accessibility assistance |
| [FrameSender](https://github.com/tyoueenn2/Sender) | Windows desktop capture and network video streaming |
| [USB Proxy UDP](https://github.com/tyoueenn2/usb-proxy-udp) | Raspberry Pi-based USB mouse proxy |

## Documentation

| Guide | Description |
|---|---|
| [Receiver Getting Started](https://github.com/tyoueenn2/Receiver/blob/main/docs/GETTING_STARTED.md) | Initial Receiver configuration |
| [Network Setup](https://github.com/tyoueenn2/Receiver/blob/main/docs/technical/SENDER.md) | Connecting FrameSender and Receiver |
| [Remote Shortcuts](https://github.com/tyoueenn2/Receiver/blob/main/docs/technical/REMOTE_SHORTCUTS.md) | Pairing and keyboard controls |
| [Network Protocol](docs/PROTOCOL.md) | Video transmission and synchronization specifications |

## Building from source

### Requirements

- Visual Studio 2022 with Desktop development with C++.
- Windows SDK 10.0.19041 or newer.
- CMake 3.24 or newer.

Open Developer PowerShell in the repository directory and run

```powershell
.\build.ps1
```

To generate a distributable ZIP package, run

```powershell
.\package.ps1
```

## Support

If you encounter a problem, please [open an issue](https://github.com/tyoueenn2/Sender/issues) and include the following information where applicable.

- Windows version and hardware specifications.
- FrameSender and Receiver versions.
- Capture method and display resolution.
- Video format and configured frame rate.
- Network connection speed.
- Relevant error messages and screenshots.

Remove any sensitive information, including pairing keys and private screen content, before submitting an issue.

## Responsible use

FrameSender was developed as a companion application for Receiver's accessibility features.

Users are responsible for ensuring that screen capture, audio transmission, and application usage comply with applicable privacy requirements and the rules of the platforms they interact with.

## Credits and acknowledgements

FrameSender uses Microsoft's Windows desktop capture technologies and third-party software libraries.

- [Desktop Duplication API](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/desktop-dup-api)
- [Windows Graphics Capture](https://learn.microsoft.com/en-us/windows/uwp/audio-video-camera/screen-capture)
- [libjpeg-turbo](https://github.com/libjpeg-turbo/libjpeg-turbo)

This software is based in part on the work of the Independent JPEG Group. See the [libjpeg-turbo notices](docs/libjpeg-turbo-LICENSE.md).

---

<div align="center">

**FrameSender**

[Download](https://github.com/tyoueenn2/Sender/actions/workflows/windows-build.yml) · [Receiver](https://github.com/tyoueenn2/Receiver) · [Issues](https://github.com/tyoueenn2/Sender/issues)

</div>
