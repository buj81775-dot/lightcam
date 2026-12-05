// BGRA (screen capture) to NV12, aspect-preserving, BT.709 limited range.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "nv12.h"

namespace lightcam {

// dw and dh must be even and at least 2; sw and sh at least 1.
inline void BgraToNv12Letterbox(const uint8_t* src, size_t srcPitch, uint32_t sw, uint32_t sh,
                                std::vector<uint8_t>& dst, uint32_t dw, uint32_t dh) {
    dst.assign(static_cast<size_t>(dw) * dh * 3 / 2, 128);
    uint8_t* luma = dst.data();
    uint8_t* chroma = luma + static_cast<size_t>(dw) * dh;
    std::memset(luma, 16, static_cast<size_t>(dw) * dh);
    const Rect r = FitRect(sw, sh, dw, dh);
    std::vector<size_t> column(r.w);
    for (uint32_t x = 0; x < r.w; ++x) column[x] = static_cast<size_t>(static_cast<uint64_t>(x) * sw / r.w) * 4;
    for (uint32_t y = 0; y < r.h; y += 2) {
        const uint8_t* in[2] = {src + srcPitch * (static_cast<uint64_t>(y) * sh / r.h),
                                src + srcPitch * (static_cast<uint64_t>(y + 1) * sh / r.h)};
        uint8_t* uv = chroma + static_cast<size_t>(dw) * ((r.y + y) / 2) + r.x;
        for (uint32_t x = 0; x < r.w; x += 2) {
            int sumB = 0, sumG = 0, sumR = 0;
            for (int j = 0; j < 2; ++j) {
                uint8_t* out = luma + static_cast<size_t>(dw) * (r.y + y + j) + r.x + x;
                for (int i = 0; i < 2; ++i) {
                    const uint8_t* p = in[j] + column[x + i];
                    const int b = p[0], g = p[1], red = p[2];
                    out[i] = static_cast<uint8_t>(16 + ((47 * red + 157 * g + 16 * b + 128) >> 8));
                    sumB += b;
                    sumG += g;
                    sumR += red;
                }
            }
            const int b = sumB / 4, g = sumG / 4, red = sumR / 4;
            uv[x] = static_cast<uint8_t>(128 + ((-26 * red - 86 * g + 112 * b + 128) >> 8));
            uv[x + 1] = static_cast<uint8_t>(128 + ((112 * red - 102 * g - 10 * b + 128) >> 8));
        }
    }
}

}  // namespace lightcam
