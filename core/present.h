// Turns whatever is in the channel into one output picture (NV12 or YUY2).
#pragma once
#include <utility>
#include "frame_channel.h"
#include "nv12.h"

namespace lightcam {

constexpr uint64_t kStaleAfterMs = 2000;

// src is tightly packed NV12; dst rows are `pitch` bytes apart.
inline void Nv12ToYuy2(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst, size_t pitch) {
    const uint8_t* chroma = src + static_cast<size_t>(w) * h;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* luma = src + static_cast<size_t>(w) * y;
        const uint8_t* uv = chroma + static_cast<size_t>(w) * (y / 2);
        uint8_t* out = dst + pitch * y;
        for (uint32_t x = 0; x < w; x += 2) {
            out[2 * x] = luma[x];
            out[2 * x + 1] = uv[x];
            out[2 * x + 2] = luma[x + 1];
            out[2 * x + 3] = uv[x + 1];
        }
    }
}

class Presenter {
public:
    // `pitchPixels` is the row length of dst in pixels (>= w). Returns true if the picture came from the app.
    // The last good frame is repeated across short stalls so consumers never see a black flash.
    bool Render(void* channel, uint64_t nowMs, uint8_t* dst, uint32_t pitchPixels, uint32_t w, uint32_t h,
                bool yuy2) {
        if (channel && ReadFrame(channel, scratch_)) std::swap(current_, scratch_);
        const bool live = !current_.nv12.empty() && nowMs < current_.timestampMs + kStaleAfterMs;
        if (!live) {
            // Dark grey with a moving line, visibly different from a frozen feed.
            current_.nv12.clear();
            placeholder_.assign(static_cast<size_t>(w) * h * 3 / 2, 128);
            std::memset(placeholder_.data(), 32, static_cast<size_t>(w) * h);
            if (h > 4)
                std::memset(&placeholder_[static_cast<size_t>(w) * ((tick_++ * 4) % (h - 4))], 120,
                            static_cast<size_t>(w) * 4);
        }
        const uint8_t* src = live ? current_.nv12.data() : placeholder_.data();
        const uint32_t sw = live ? current_.width : w, sh = live ? current_.height : h;
        if (!yuy2) {
            ScaleLetterbox(src, sw, sh, dst, pitchPixels, w, h);
        } else {
            temp_.resize(static_cast<size_t>(w) * h * 3 / 2);
            ScaleLetterbox(src, sw, sh, temp_.data(), w, w, h);
            Nv12ToYuy2(temp_.data(), w, h, dst, static_cast<size_t>(pitchPixels) * 2);
        }
        return live;
    }

private:
    Frame current_, scratch_;
    std::vector<uint8_t> temp_, placeholder_;
    uint64_t tick_ = 0;
};

}  // namespace lightcam
