// Picture-in-picture placement and blitting for NV12.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "nv12.h"

namespace lightcam {

enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };

// Rectangle `percent` of the canvas width, keeping the source aspect ratio, inset from a corner.
// Canvas sides must be at least 64, source sides at least 1. All results are even and inside the canvas.
inline Rect PipRect(uint32_t cw, uint32_t ch, uint32_t sw, uint32_t sh, uint32_t percent, Corner corner) {
    if (percent < 10) percent = 10;
    if (percent > 60) percent = 60;
    const uint32_t margin = ((cw < ch ? cw : ch) / 45) & ~1u;
    const Rect fit = FitRect(sw, sh, (cw * percent / 100) & ~1u, (ch - 2 * margin) & ~1u);
    const bool right = corner == Corner::TopRight || corner == Corner::BottomRight;
    const bool bottom = corner == Corner::BottomLeft || corner == Corner::BottomRight;
    const uint32_t x = right ? (cw - margin - fit.w) & ~1u : margin;
    const uint32_t y = bottom ? (ch - margin - fit.h) & ~1u : margin;
    return {x, y, fit.w, fit.h};
}

// Copies a tightly packed NV12 tile of size r.w x r.h onto a tightly packed NV12 canvas.
// Returns false, writing nothing, if the rectangle is odd or does not fit.
inline bool BlitNv12(uint8_t* canvas, uint32_t cw, uint32_t ch, const uint8_t* tile, const Rect& r) {
    if (((r.x | r.y | r.w | r.h) & 1) || r.w > cw || r.h > ch || r.x > cw - r.w || r.y > ch - r.h) return false;
    for (uint32_t y = 0; y < r.h; ++y)
        std::memcpy(canvas + static_cast<size_t>(cw) * (r.y + y) + r.x, tile + static_cast<size_t>(r.w) * y, r.w);
    uint8_t* chroma = canvas + static_cast<size_t>(cw) * ch;
    const uint8_t* tileChroma = tile + static_cast<size_t>(r.w) * r.h;
    for (uint32_t y = 0; y < r.h / 2; ++y)
        std::memcpy(chroma + static_cast<size_t>(cw) * (r.y / 2 + y) + r.x,
                    tileChroma + static_cast<size_t>(r.w) * y, r.w);
    return true;
}

}  // namespace lightcam
