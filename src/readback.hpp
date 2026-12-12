#pragma once
#include "frame_wire.hpp"
#if defined(_M_X64) || defined(__x86_64__)
#include <tmmintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#endif

namespace frame_sender {
namespace detail {
inline void scalar_rgb(const uint8_t* src, uint8_t* dst, size_t count) {
    for (size_t i = 0; i < count; ++i, src += 4, dst += 3) {
        dst[0] = src[2];
        dst[1] = src[1];
        dst[2] = src[0];
    }
}

#if defined(_M_X64) || defined(__x86_64__)
inline bool supports_shuffle() {
#ifdef _MSC_VER
    int cpu[4]{};
    __cpuid(cpu, 1);
    return (cpu[2] & (1 << 9)) != 0;
#else
    return __builtin_cpu_supports("ssse3");
#endif
}

#ifndef _MSC_VER
__attribute__((target("ssse3")))
#endif
inline void shuffle_rgb(const uint8_t* src, uint8_t* dst, size_t count) {
    // Four groups of B,G,R,X become three exact 16-byte stores, including on the last row.
    const auto mask = _mm_setr_epi8(2,1,0,6,5,4,10,9,8,14,13,12,-1,-1,-1,-1);
    while (count >= 16) {
        const auto* p = reinterpret_cast<const __m128i*>(src);
        auto* q = reinterpret_cast<__m128i*>(dst);
        const auto a = _mm_shuffle_epi8(_mm_loadu_si128(p), mask);
        const auto b = _mm_shuffle_epi8(_mm_loadu_si128(p+1), mask);
        const auto c = _mm_shuffle_epi8(_mm_loadu_si128(p+2), mask);
        const auto d = _mm_shuffle_epi8(_mm_loadu_si128(p+3), mask);
        _mm_storeu_si128(q, _mm_or_si128(a, _mm_slli_si128(b,12)));
        _mm_storeu_si128(q+1, _mm_or_si128(_mm_srli_si128(b,4), _mm_slli_si128(c,8)));
        _mm_storeu_si128(q+2, _mm_or_si128(_mm_srli_si128(c,8), _mm_slli_si128(d,4)));
        src += 64;
        dst += 48;
        count -= 16;
    }
    scalar_rgb(src, dst, count);
}
#endif
} // namespace detail

// The mapped surface is owned by the capture backend and is valid only until Unmap.
inline void read_pixels(CapturedFrame& frame, const void* source, size_t pitch, bool force_opaque) {
    size_t width = frame.width, rows = frame.height;
    if (!source || !width || !rows || pitch < width * 4)
        throw std::runtime_error("Invalid desktop readback surface");
    const auto* src = static_cast<const uint8_t*>(source);
    const bool rgb = frame.format == PixelFormat::rgb24;
    const size_t stride = width * (rgb ? 3 : 4);
    frame.pixels.resize(stride * rows);
    auto* dst = frame.pixels.data();
    if (pitch == width * 4) {
        width *= rows;
        rows = 1;
    }
    if (rgb) {
#if defined(_M_X64) || defined(__x86_64__)
        static const auto convert = detail::supports_shuffle() ? detail::shuffle_rgb : detail::scalar_rgb;
#else
        constexpr auto convert = detail::scalar_rgb;
#endif
        for (size_t y = 0; y < rows; ++y)
            convert(src + y * pitch, dst + y * stride, width);
    } else if (force_opaque) {
        // GDI leaves the high byte undefined. Set alpha as part of the copy.
        for (size_t y = 0; y < rows; ++y)
            for (size_t x = 0; x < width; ++x) {
                uint32_t pixel;
                std::memcpy(&pixel, src + y * pitch + x * 4, 4);
                pixel |= 0xff000000u;
                std::memcpy(dst + y * stride + x * 4, &pixel, 4);
            }
    } else {
        for (size_t y = 0; y < rows; ++y)
            std::memcpy(dst + y * stride, src + y * pitch, width * 4);
    }
}
} // namespace frame_sender
