#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace frame_sender {
// Keep the period representable in signed nanoseconds with room for the current
// monotonic timestamp. Preserve fractional rates for time-lapse capture.
inline int64_t frame_interval_ns(double fps) {
    if (fps == 0)
        return 0;
    if (!std::isfinite(fps) || fps < 1e-9 || fps > 1000)
        throw std::invalid_argument("FPS must be 0 or between 1e-9 and 1000");
    return int64_t(1e9 / fps);
}

enum class CaptureMethod { dxgi, wgc, gdi };

struct CaptureMethodInfo {
    CaptureMethod method;
    std::string_view name;
    std::string_view description;
};

inline constexpr std::array capture_methods{
    CaptureMethodInfo{CaptureMethod::dxgi, "dxgi",
                      "DXGI Desktop Duplication (default): GPU desktop capture with presentation "
                      "timestamps; unrotated displays only."},
    CaptureMethodInfo{CaptureMethod::wgc, "wgc",
                      "Windows Graphics Capture: GPU monitor capture on Windows 10 2004+; "
                      "keeps the system capture border and excludes the cursor."},
    CaptureMethodInfo{CaptureMethod::gdi, "gdi",
                      "GDI BitBlt: CPU-readable desktop snapshots for compatibility; polls at "
                      "60 FPS by default and may miss hardware overlays or exclusive fullscreen."}};

inline std::optional<CaptureMethod> parse_capture_method(std::string_view name) {
    for (const auto& info : capture_methods)
        if (info.name == name)
            return info.method;
    return std::nullopt;
}

enum class PixelFormat : uint8_t { rgb24 = 1, bgra = 2, rgb565 = 3, jpeg98 = 4 };
inline const char* format_name(PixelFormat format) {
    switch (format) {
    case PixelFormat::rgb24: return "rgb24";
    case PixelFormat::bgra: return "bgra";
    case PixelFormat::rgb565: return "rgb565";
    case PixelFormat::jpeg98: return "jpeg98";
    }
    return "unknown";
}

inline size_t pack_rgb24(std::span<uint8_t> bgra) {
    size_t out = 0;
    for (size_t i = 0; i < bgra.size() / 4 * 4; i += 4) {
        const auto blue = bgra[i], green = bgra[i + 1], red = bgra[i + 2];
        bgra[out++] = red;
        bgra[out++] = green;
        bgra[out++] = blue;
    }
    return out;
}

struct Crop {
    uint32_t left, top, width, height;
};

inline std::optional<Crop> center_crop(uint32_t source_width, uint32_t source_height,
                                       uint32_t width, uint32_t height) {
    if (!width || !height || width > source_width || height > source_height)
        return std::nullopt;
    return Crop{(source_width - width) / 2, (source_height - height) / 2, width, height};
}
} // namespace frame_sender
