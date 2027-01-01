#pragma once
#include "readback.hpp"
#include <chrono>
#include <d3d11.h>
#include <wrl/client.h>

namespace frame_sender {
// One acquisition and synchronous socket write. Only the staging texture
// stays mapped after acquisition, never the DXGI or WGC source surface.
class GpuReadback {
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    std::span<const uint8_t> borrowed_;

  public:
    GpuReadback() = default;
    GpuReadback(const GpuReadback&) = delete;
    GpuReadback& operator=(const GpuReadback&) = delete;
    ~GpuReadback() { release(); }

    void release() {
        if (staging_) {
            context_->Unmap(staging_.Get(), 0);
            borrowed_ = {};
            staging_.Reset();
            context_.Reset();
        }
    }

    HRESULT map(ID3D11DeviceContext* context, ID3D11Texture2D* staging, CapturedFrame& frame,
                bool low_latency = false) {
        release();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr = DXGI_ERROR_WAS_STILL_DRAWING;
        if (low_latency) {
            // Submit once. Probe only this frame, never a previous staging texture.
            using Clock = std::chrono::steady_clock;
            const auto until = Clock::now() + std::chrono::microseconds(1800);
            context->Flush();
            do {
                hr = context->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
                if (hr != DXGI_ERROR_WAS_STILL_DRAWING)
                    break;
                for (int i = 0; i < 32; ++i)
                    YieldProcessor();
            } while (Clock::now() < until);
        }
        // Keep the original blocking behavior on timeout, without queuing another frame.
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) return hr;
        context_ = context;
        staging_ = staging;
        if (frame.format == PixelFormat::bgra && mapped.RowPitch == size_t(frame.width) * 4) {
            borrowed_ = {static_cast<const uint8_t*>(mapped.pData), size_t(mapped.RowPitch) * frame.height};
        } else {
            read_pixels(frame, mapped.pData, mapped.RowPitch, false);
            release();
        }
        return hr;
    }

    FrameView view(const CapturedFrame& frame) const {
        if (borrowed_.empty()) return frame;
        return {frame.width, frame.height, frame.capture_ns, frame.format, borrowed_};
    }
};
} // namespace frame_sender
