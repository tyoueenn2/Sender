#pragma once

#include "capture_options.hpp"

namespace frame_sender {
// DXGI reports half-open desktop rectangles. Only a complete dirty-only
// metadata list can prove the previous staging texture is still current.
template<class Rect>
bool crop_unchanged(Crop crop, std::span<const Rect> dirty, size_t metadata_bytes) {
    if (dirty.empty() || dirty.size_bytes() != metadata_bytes)
        return false; // Also covers move records, which share the metadata budget.
    for (const auto& r : dirty) {
        if (r.left < 0 || r.top < 0 || r.left >= r.right || r.top >= r.bottom)
            return false;
        if (uint32_t(r.left) < crop.left + crop.width && uint32_t(r.right) > crop.left &&
            uint32_t(r.top) < crop.top + crop.height && uint32_t(r.bottom) > crop.top)
            return false;
    }
    return true;
}
} // namespace frame_sender
