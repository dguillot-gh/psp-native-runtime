#pragma once
// Frame-time breakdown for performance work (2026-11-18, BBS 60 FPS). Off unless PSPRECOMP_PERF=1 (or
// set_enabled). Code wraps its expensive work in `psphost::perf::Scope scope(psphost::perf::Ge);` and the frame
// flip calls frame_tick(); every 2 s one line goes to stderr:
//   [perf] fps=31.9 frame=31.3ms max=48.0 | ge=8.1 present=9.0 (gpu_wait=6.5 acquire=0.3 qpresent=1.9)
//          pace=0.0 sas=1.2 atrac=0.4 other=12.6  (ms per frame)
// "other" = wall time not in a top-level bucket: the game's lifted code plus every other HLE.
// A single frame over 45 ms also prints its own breakdown at once (2026-11-20, BBS hitch on being hit):
//   [hitch] 83.2ms | ge=2.1 present=3.0 (gpu_wait=2.2) pace=0.0 sas=1.1 atrac=60.4 other=16.6
// Single game thread: buckets are plain atomics so the Vulkan/audio threads may add too.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace psphost::perf {

enum Bucket : int {
    Ge,          // GE display-list execution (decode + record draws)
    Present,     // frame finish + present (contains the next three)
    GpuWait,     //   waiting for the previous frame's GPU work
    Acquire,     //   vkAcquireNextImage
    QueuePresent,//   vkQueuePresent
    PaceSleep,   // real-time pacer sleeping (we are ahead of the wall clock)
    Sas,         // SAS mixing
    Atrac,       // Atrac frame decoding
    Count
};

using Clock = std::chrono::steady_clock;

inline std::atomic<bool> &enabled_flag() {
    static std::atomic<bool> flag{std::getenv("PSPRECOMP_PERF") != nullptr};
    return flag;
}
inline bool enabled() noexcept { return enabled_flag().load(std::memory_order_relaxed); }
inline void set_enabled(bool on) noexcept { enabled_flag().store(on, std::memory_order_relaxed); }

inline std::array<std::atomic<std::uint64_t>, Count> &totals() {
    static std::array<std::atomic<std::uint64_t>, Count> t{};
    return t;
}

inline void add(Bucket b, std::uint64_t ns) noexcept { totals()[b].fetch_add(ns, std::memory_order_relaxed); }

struct Scope {
    Bucket bucket;
    bool on;
    Clock::time_point start;
    explicit Scope(Bucket b) noexcept : bucket(b), on(enabled()), start(on ? Clock::now() : Clock::time_point{}) {}
    ~Scope() {
        if (on) add(bucket, static_cast<std::uint64_t>(
                                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count()));
    }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
};

// Call once per game frame (sceDisplaySetFrameBuf).
inline void frame_tick() noexcept {
    if (!enabled()) return;
    static Clock::time_point window_start = Clock::now();
    static Clock::time_point last_frame = window_start;
    static std::uint32_t frames = 0u;
    static double max_frame_ms = 0.0;
    const Clock::time_point now = Clock::now();
    const double frame_ms = std::chrono::duration<double, std::milli>(now - last_frame).count();
    last_frame = now;
    // Per-frame view of the buckets (the totals keep running for the 2 s line).
    static std::array<std::uint64_t, Count> last_totals{};
    std::array<double, Count> frame_bucket{};
    for (int i = 0; i < Count; ++i) {
        const std::uint64_t v = totals()[i].load(std::memory_order_relaxed);
        frame_bucket[i] = v >= last_totals[i] ? static_cast<double>(v - last_totals[i]) / 1e6 : 0.0;
        last_totals[i] = v;
    }
    if (frame_ms > 45.0 && frames > 0u) {
        const double frame_other = frame_ms - frame_bucket[Ge] - frame_bucket[Present] - frame_bucket[PaceSleep] -
                                   frame_bucket[Sas] - frame_bucket[Atrac];
        std::fprintf(stderr, "[hitch] %.1fms | ge=%.1f present=%.1f (gpu_wait=%.1f) pace=%.1f sas=%.1f atrac=%.1f "
                             "other=%.1f\n",
                     frame_ms, frame_bucket[Ge], frame_bucket[Present], frame_bucket[GpuWait],
                     frame_bucket[PaceSleep], frame_bucket[Sas], frame_bucket[Atrac], frame_other);
    }
    if (frame_ms > max_frame_ms) max_frame_ms = frame_ms;
    ++frames;
    const double window_ms = std::chrono::duration<double, std::milli>(now - window_start).count();
    if (window_ms < 2000.0 || frames == 0u) return;
    std::array<double, Count> ms{};
    for (int i = 0; i < Count; ++i) {
        ms[i] = static_cast<double>(totals()[i].exchange(0u, std::memory_order_relaxed)) / 1e6 / frames;
        last_totals[i] = 0u;
    }
    const double per_frame = window_ms / frames;
    const double other = per_frame - ms[Ge] - ms[Present] - ms[PaceSleep] - ms[Sas] - ms[Atrac];
    std::fprintf(stderr,
                 "[perf] fps=%.1f frame=%.1fms max=%.1f | ge=%.1f present=%.1f (gpu_wait=%.1f acquire=%.1f "
                 "qpresent=%.1f) pace=%.1f sas=%.1f atrac=%.1f other=%.1f\n",
                 frames * 1000.0 / window_ms, per_frame, max_frame_ms, ms[Ge], ms[Present], ms[GpuWait],
                 ms[Acquire], ms[QueuePresent], ms[PaceSleep], ms[Sas], ms[Atrac], other);
    window_start = now;
    frames = 0u;
    max_frame_ms = 0.0;
}

} // namespace psphost::perf
