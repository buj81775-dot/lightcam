// NV12 helpers: aspect-preserving scale (letterbox) and a moving test pattern.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace lightcam {

struct Rect { uint32_t x, y, w, h; };

// Largest even-aligned rectangle with the source aspect ratio centred in dst.
inline Rect FitRect(uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    uint32_t w = dw, h = static_cast<uint32_t>(static_cast<uint64_t>(dw) * sh / sw);
    if (h > dh) {
        h = dh;
        w = static_cast<uint32_t>(static_cast<uint64_t>(dh) * sw / sh);
    }
    w &= ~1u;
    h &= ~1u;
    if (w < 2) w = 2;
    if (h < 2) h = 2;
    return {((dw - w) / 2) & ~1u, ((dh - h) / 2) & ~1u, w, h};
}

// src is tightly packed. dst has `pitch` bytes per row, UV plane at dst + pitch * dh.
// All dimensions must be even and at least 2.
inline void ScaleLetterbox(const uint8_t* src, uint32_t sw, uint32_t sh,
                           uint8_t* dst, ptrdiff_t pitch, uint32_t dw, uint32_t dh) {
    uint8_t* dstUv = dst + pitch * dh;
    if (sw == dw && sh == dh) {
        for (uint32_t y = 0; y < dh; ++y) std::memcpy(dst + pitch * y, src + static_cast<size_t>(sw) * y, dw);
        const uint8_t* srcUv = src + static_cast<size_t>(sw) * sh;
        for (uint32_t y = 0; y < dh / 2; ++y) std::memcpy(dstUv + pitch * y, srcUv + static_cast<size_t>(sw) * y, dw);
        return;
    }
    for (uint32_t y = 0; y < dh; ++y) std::memset(dst + pitch * y, 16, dw);
    for (uint32_t y = 0; y < dh / 2; ++y) std::memset(dstUv + pitch * y, 128, dw);

    const Rect r = FitRect(sw, sh, dw, dh);
    std::vector<uint32_t> map(r.w);
    for (uint32_t x = 0; x < r.w; ++x) map[x] = static_cast<uint32_t>(static_cast<uint64_t>(x) * sw / r.w);
    for (uint32_t y = 0; y < r.h; ++y) {
        const uint8_t* in = src + static_cast<size_t>(sw) * (static_cast<uint64_t>(y) * sh / r.h);
        uint8_t* out = dst + pitch * (r.y + y) + r.x;
        for (uint32_t x = 0; x < r.w; ++x) out[x] = in[map[x]];
    }
    const uint8_t* srcUv = src + static_cast<size_t>(sw) * sh;
    for (uint32_t y = 0; y < r.h / 2; ++y) {
        const uint8_t* in = srcUv + static_cast<size_t>(sw) * (static_cast<uint64_t>(y) * (sh / 2) / (r.h / 2));
        uint8_t* out = dstUv + pitch * (r.y / 2 + y) + r.x;
        for (uint32_t x = 0; x < r.w / 2; ++x) {
            const uint32_t sx = static_cast<uint32_t>(static_cast<uint64_t>(x) * (sw / 2) / (r.w / 2));
            out[2 * x] = in[2 * sx];
            out[2 * x + 1] = in[2 * sx + 1];
        }
    }
}

// Eight colour bars with a white block that moves every frame (BT.709 limited range).
inline void TestPattern(std::vector<uint8_t>& out, uint32_t w, uint32_t h, uint64_t frame) {
    static const uint8_t bars[8][3] = {{180, 128, 128}, {168, 44, 136}, {145, 147, 44}, {133, 63, 52},
                                       {63, 193, 204},  {51, 109, 212}, {28, 212, 120}, {16, 128, 128}};
    out.resize(static_cast<size_t>(w) * h * 3 / 2);
    uint8_t* uv = out.data() + static_cast<size_t>(w) * h;
    for (uint32_t x = 0; x < w; ++x) out[x] = bars[x * 8 / w][0];
    for (uint32_t y = 1; y < h; ++y) std::memcpy(&out[static_cast<size_t>(w) * y], out.data(), w);
    for (uint32_t x = 0; x < w; x += 2) {
        uv[x] = bars[x * 8 / w][1];
        uv[x + 1] = bars[x * 8 / w][2];
    }
    for (uint32_t y = 1; y < h / 2; ++y) std::memcpy(uv + static_cast<size_t>(w) * y, uv, w);
    const uint32_t side = ((w < h ? w : h) / 8) & ~1u;
    if (side < 2 || side >= w) return;
    const uint32_t bx = static_cast<uint32_t>((frame * 8) % (w - side)) & ~1u;
    const uint32_t by = ((h - side) / 2) & ~1u;
    for (uint32_t y = 0; y < side; ++y) std::memset(&out[static_cast<size_t>(w) * (by + y) + bx], 235, side);
    for (uint32_t y = 0; y < side / 2; ++y) std::memset(uv + static_cast<size_t>(w) * (by / 2 + y) + bx, 128, side);
}

}  // namespace lightcam
