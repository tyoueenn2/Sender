#pragma once
#include "readback.hpp"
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

    HRESULT map(ID3D11DeviceContext* context, ID3D11Texture2D* staging, CapturedFrame& frame) {
        release();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const auto hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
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
