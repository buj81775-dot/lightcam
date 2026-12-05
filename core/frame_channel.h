// Lock-free "latest frame wins" channel over a block of shared memory.
// One writer (the app), any number of readers (the camera source).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace lightcam {

constexpr uint32_t kMagic = 0x314D434C;  // "LCM1"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kSlots = 3;
constexpr uint32_t kMaxSide = 1920;
constexpr size_t kMaxFrameBytes = 1920u * 1080u * 3u / 2u;

struct SlotHeader {
    std::atomic<uint32_t> sequence;  // odd while being written
    uint32_t width;
    uint32_t height;
    uint32_t reserved;
    uint64_t timestampMs;
};

struct ChannelHeader {
    std::atomic<uint32_t> magic;
    uint32_t version;
    std::atomic<uint32_t> latest;  // 0 = nothing yet, otherwise slot index + 1
    uint32_t reserved;
    SlotHeader slots[kSlots];
};

static_assert(std::atomic<uint32_t>::is_always_lock_free, "atomics must work across processes");

constexpr size_t kChannelBytes = sizeof(ChannelHeader) + kSlots * kMaxFrameBytes;

inline bool ValidSize(uint32_t w, uint32_t h) {
    return w >= 2 && h >= 2 && w <= kMaxSide && h <= kMaxSide && !(w & 1) && !(h & 1) &&
           static_cast<size_t>(w) * h * 3 / 2 <= kMaxFrameBytes;
}

inline uint8_t* SlotData(void* base, uint32_t slot) {
    return static_cast<uint8_t*>(base) + sizeof(ChannelHeader) + slot * kMaxFrameBytes;
}

// Called by whoever creates the mapping. Safe to call again on an existing channel.
inline void InitChannel(void* base) {
    auto* h = static_cast<ChannelHeader*>(base);
    if (h->magic.load(std::memory_order_acquire) == kMagic) return;
    h->version = kVersion;
    h->latest.store(0, std::memory_order_relaxed);
    for (auto& s : h->slots) s.sequence.store(0, std::memory_order_relaxed);
    h->magic.store(kMagic, std::memory_order_release);
}

inline bool WriteFrame(void* base, const uint8_t* nv12, uint32_t w, uint32_t h, uint64_t nowMs) {
    auto* ch = static_cast<ChannelHeader*>(base);
    if (ch->magic.load(std::memory_order_acquire) != kMagic || ch->version != kVersion) return false;
    if (!ValidSize(w, h)) return false;
    const uint32_t slot = ch->latest.load(std::memory_order_relaxed) % kSlots;  // the one after latest
    SlotHeader& s = ch->slots[slot];
    const uint32_t seq = s.sequence.load(std::memory_order_relaxed) | 1u;  // recovers from a dead writer
    s.sequence.store(seq, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    s.width = w;
    s.height = h;
    s.timestampMs = nowMs;
    std::memcpy(SlotData(base, slot), nv12, static_cast<size_t>(w) * h * 3 / 2);
    s.sequence.store(seq + 1, std::memory_order_release);
    ch->latest.store(slot + 1, std::memory_order_release);
    return true;
}

struct Frame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t timestampMs = 0;
    std::vector<uint8_t> nv12;
};

// Returns false when there is no consistent frame; `out` is then unspecified,
// so callers should read into a scratch frame and swap on success.
// The memory is writable by other processes, so every field is validated.
inline bool ReadFrame(void* base, Frame& out) {
    auto* ch = static_cast<ChannelHeader*>(base);
    if (ch->magic.load(std::memory_order_acquire) != kMagic || ch->version != kVersion) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const uint32_t latest = ch->latest.load(std::memory_order_acquire);
        if (latest == 0 || latest > kSlots) return false;
        SlotHeader& s = ch->slots[latest - 1];
        const uint32_t before = s.sequence.load(std::memory_order_acquire);
        if (before & 1) continue;
        const uint32_t w = s.width, h = s.height;
        const uint64_t ts = s.timestampMs;
        if (!ValidSize(w, h)) continue;
        out.nv12.resize(static_cast<size_t>(w) * h * 3 / 2);
        std::memcpy(out.nv12.data(), SlotData(base, latest - 1), out.nv12.size());
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.sequence.load(std::memory_order_relaxed) != before) continue;
        out.width = w;
        out.height = h;
        out.timestampMs = ts;
        return true;
    }
    return false;
}

}  // namespace lightcam
