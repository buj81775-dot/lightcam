#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

#include "../core/bgra.h"
#include "../core/compose.h"
#include "../core/frame_channel.h"
#include "../core/nv12.h"
#include "../core/present.h"

using namespace lightcam;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    std::unique_ptr<uint64_t[]> memory(new uint64_t[kChannelBytes / 8 + 1]());
    void* base = memory.get();
    Frame f;
    std::vector<uint8_t> src;
    TestPattern(src, 1280, 720, 0);

    CHECK(!WriteFrame(base, src.data(), 1280, 720, 1));  // not initialised
    InitChannel(base);
    CHECK(!ReadFrame(base, f));                           // empty
    CHECK(!WriteFrame(base, src.data(), 1281, 720, 1));  // odd width
    CHECK(!WriteFrame(base, src.data(), 1920, 1920, 1)); // too large
    CHECK(WriteFrame(base, src.data(), 1280, 720, 42));
    CHECK(ReadFrame(base, f) && f.width == 1280 && f.height == 720 && f.timestampMs == 42 && f.nv12 == src);

    // Corrupted header from another process must be rejected.
    auto* h = static_cast<ChannelHeader*>(base);
    const uint32_t latest = h->latest.load();
    h->slots[latest - 1].width = 100000;
    CHECK(!ReadFrame(base, f));
    h->latest.store(99);
    CHECK(!ReadFrame(base, f));
    h->latest.store(0);

    // Concurrent writer/reader: a frame returned to the reader is never torn.
    std::atomic<bool> done{false};
    std::thread writer([&] {
        std::vector<uint8_t> buf(640 * 360 * 3 / 2);
        for (int i = 0; i < 3000; ++i) {
            std::memset(buf.data(), i & 0xFF, buf.size());
            CHECK(WriteFrame(base, buf.data(), 640, 360, static_cast<uint64_t>(i)));
        }
        done = true;
    });
    int reads = 0;
    while (!done || reads == 0) {
        if (!ReadFrame(base, f)) continue;
        ++reads;
        const uint8_t expected = static_cast<uint8_t>(f.timestampMs & 0xFF);
        for (uint8_t b : f.nv12) CHECK(b == expected);
    }
    writer.join();

    // Letterbox: all output sizes, with row padding that must stay untouched.
    const uint32_t sizes[][2] = {{1920, 1080}, {1280, 720}, {1080, 1920}, {720, 1280}};
    for (auto& s : sizes) {
        for (auto& d : sizes) {
            TestPattern(src, s[0], s[1], 3);
            const ptrdiff_t pitch = d[0] + 64;
            std::vector<uint8_t> dst(static_cast<size_t>(pitch) * d[1] * 3 / 2, 0xAB);
            ScaleLetterbox(src.data(), s[0], s[1], dst.data(), pitch, d[0], d[1]);
            const Rect r = FitRect(s[0], s[1], d[0], d[1]);
            CHECK(r.x + r.w <= d[0] && r.y + r.h <= d[1]);
            for (size_t row = 0; row < d[1] * 3 / 2; ++row) CHECK(dst[row * pitch + d[0]] == 0xAB);
            if (r.y > 0) CHECK(dst[0] == 16);
            CHECK(dst[static_cast<size_t>(pitch) * r.y + r.x] == src[0]);
        }
    }
    // BGRA conversion: known colours, row padding, odd source sizes, letterbox bars.
    const uint8_t colours[][6] = {{255, 255, 255, 235, 128, 128}, {0, 0, 0, 16, 128, 128},
                                  {0, 0, 255, 63, 102, 240}, {255, 0, 0, 32, 240, 118}};  // B,G,R -> Y,U,V
    for (auto& c : colours) {
        const uint32_t sw = 801, sh = 601;
        const size_t pitch = sw * 4 + 12;
        std::vector<uint8_t> bgra(pitch * sh);
        for (uint32_t y = 0; y < sh; ++y)
            for (uint32_t x = 0; x < sw; ++x) std::memcpy(&bgra[pitch * y + x * 4], c, 3);
        std::vector<uint8_t> out;
        BgraToNv12Letterbox(bgra.data(), pitch, sw, sh, out, 1920, 1080);
        const Rect r = FitRect(sw, sh, 1920, 1080);
        const size_t at = static_cast<size_t>(1920) * (r.y + r.h / 2) + r.x + r.w / 2;
        CHECK(std::abs(out[at] - c[3]) <= 1);
        const size_t uvAt = static_cast<size_t>(1920) * 1080 + static_cast<size_t>(1920) * 270 + 960;
        CHECK(std::abs(out[uvAt] - c[4]) <= 1 && std::abs(out[uvAt + 1] - c[5]) <= 1);
        CHECK(out[0] == 16 && out[1920 * 1080] == 128);  // bar left of the picture
    }
    // Presenter: placeholder, live frame in both formats, repeat across a stall, stale fallback.
    {
        std::unique_ptr<uint64_t[]> m(new uint64_t[kChannelBytes / 8 + 1]());
        InitChannel(m.get());
        Presenter p;
        const uint32_t w = 1280, h = 720, pitch = w + 16;
        std::vector<uint8_t> nv(static_cast<size_t>(pitch) * h * 3 / 2, 0xAB);
        CHECK(!p.Render(m.get(), 1000, nv.data(), pitch, w, h, false));
        CHECK(!p.Render(nullptr, 1000, nv.data(), pitch, w, h, false));
        TestPattern(src, w, h, 0);
        CHECK(WriteFrame(m.get(), src.data(), w, h, 5000));
        CHECK(p.Render(m.get(), 5001, nv.data(), pitch, w, h, false));
        CHECK(nv[0] == 180 && nv[w] == 0xAB && nv[static_cast<size_t>(pitch) * h] == 128);
        std::vector<uint8_t> yuy(static_cast<size_t>(pitch) * 2 * h, 0xAB);
        CHECK(p.Render(m.get(), 6999, yuy.data(), pitch, w, h, true));
        CHECK(yuy[0] == 180 && yuy[1] == 128 && yuy[2] == 180 && yuy[3] == 128 && yuy[w * 2] == 0xAB);
        CHECK(yuy[(static_cast<size_t>(pitch) * 2) * (h - 1) + 2 * 200] == src[200]);
        CHECK(!p.Render(m.get(), 7000, nv.data(), pitch, w, h, false));
        CHECK(nv[static_cast<size_t>(pitch) * 100] == 32);
    }
    // Picture-in-picture: every corner, size and aspect stays inside the canvas.
    {
        const uint32_t cams[][2] = {{640, 480}, {1280, 720}, {720, 1280}, {1, 1000}, {1000, 1}};
        const uint32_t canvases[][2] = {{1920, 1080}, {1080, 1920}};
        for (auto& c : canvases) {
            for (auto& cam : cams) {
                for (int corner = 0; corner < 4; ++corner) {
                    for (uint32_t percent : {0u, 10u, 28u, 60u, 500u}) {
                        const Rect r = PipRect(c[0], c[1], cam[0], cam[1], percent, static_cast<Corner>(corner));
                        std::vector<uint8_t> canvas(static_cast<size_t>(c[0]) * c[1] * 3 / 2, 7);
                        std::vector<uint8_t> tile(static_cast<size_t>(r.w) * r.h * 3 / 2, 200);
                        CHECK(BlitNv12(canvas.data(), c[0], c[1], tile.data(), r));
                        CHECK(canvas[static_cast<size_t>(c[0]) * r.y + r.x] == 200);
                        size_t changed = 0;
                        for (uint8_t b : canvas) changed += b == 200;
                        CHECK(changed == tile.size());
                    }
                }
            }
        }
        const Rect br = PipRect(1920, 1080, 1280, 720, 25, Corner::BottomRight);
        CHECK(br.w == 480 && br.h == 270 && br.x + br.w == 1896 && br.y + br.h == 1056);
        uint8_t small[24] = {};
        CHECK(!BlitNv12(small, 4, 4, small, {2, 2, 4, 4}));
        CHECK(!BlitNv12(small, 4, 4, small, {1, 0, 2, 2}));
    }
    std::printf("core tests passed (%d concurrent reads)\n", reads);
    return 0;
}
