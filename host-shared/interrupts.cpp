#include "interrupts.hpp"
#include "state_io.hpp"
#include "perf_stats.hpp"

#include "guest_calls.hpp"

#include "psprecomp/common.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <cstdlib>
#include <iostream>
#include <map>
#include <unordered_set>
#include <thread>
#include <vector>

namespace psphost {
namespace {

struct SubInterruptRecord {
    std::uint32_t handler{};
    std::uint32_t argument{};
    bool enabled{};
    bool occurred{};
};
// Ordered by (interrupt, sub) so handlers run in sub-number order.
std::map<std::uint64_t, SubInterruptRecord> sub_interrupts;
// Threads whose vblank handlers already ran for the vblank-wait call they're re-entering.
std::unordered_set<std::int32_t> vblank_delivered;

// sceKernelSetAlarm: a handler(common) due after N microseconds. Bring-up runs
// far slower than a PSP, so time is virtual: it moves on vblank deliveries (one
// frame) and on waits that say how long they last (deliver_alarms).
// BRINGUP: periodic with the first interval. A PSP re-arms the alarm with the
// handler's return value (0 = stop), which a guest call chain does not hand
// back; BBS's Sd:: timers stopped after one tick when this was one-shot (11/03).
struct Alarm {
    std::uint64_t due_us{};
    std::uint64_t interval_us{};
    std::uint32_t handler{};
    std::uint32_t common{};
};
// Threads whose alarm handlers already ran for the wait call they're re-entering.
std::unordered_set<std::int32_t> alarm_delivered;
constexpr std::uint64_t kVblankUs = 16683u;
std::uint64_t virtual_us = 0u;
// The vblank interrupt follows the (virtual) clock, as on a PSP, not only the vblank-wait HLEs: BBS's FlipThread is
// woken by its vblank handler while no thread waits for vblank (user_main waits on a semaphore FlipThread signals),
// so with vblank tied to waits alone the game never flipped a frame (11/03).
std::uint64_t next_vblank_us = kVblankUs;
// Vblanks so far (sceDisplayGetVcount): one per collect_vblank_handlers, i.e. per
// virtual-clock frame and per vblank-wait delivery, whether or not a thread waits.
std::uint64_t vblank_counter = 0u;
std::map<std::int32_t, Alarm> alarms;
std::int32_t next_alarm_uid = 0xA00;   // clear of the per-game uid ranges (0x500-0x9FF)

std::uint64_t key(std::uint32_t interrupt_number, std::uint32_t sub_number) {
    return (static_cast<std::uint64_t>(interrupt_number) << 32u) | sub_number;
}

bool diag_enabled() {
    static const bool enabled = std::getenv("PSPRECOMP_GE_DIAG") != nullptr ||
                                std::getenv("PSPRECOMP_THREAD_DIAG") != nullptr;
    return enabled;
}

// Real-time pacing (opt-in, set_real_time_pacing): every guest thread's wait
// moves the one virtual clock on, so with several threads waiting it ran ~1.4x
// real time on BBS -- audio scheduled on it piled up ahead of the speaker
// (370 ms latency, overrun drops). When the clock gets ahead of the wall clock,
// the host thread sleeps the difference; when emulation falls behind, the lag
// beyond kMaxLagUs is forgiven so it never races to catch up. 2026-11-17.
bool real_time_pacing = false;
constexpr std::int64_t kMaxLagUs = 100'000;
// Pacer origin (namespace scope so a save-state load can re-anchor it).
std::chrono::steady_clock::time_point pace_origin = std::chrono::steady_clock::now();
std::int64_t pace_forgiven_us = 0;
// Fast-forward (2026-12-01): virtual time may run `pace_speed` times faster than real time. The pacer's line is
// pace_base_virtual + (real time since pace_origin - forgiven) * speed; changing the speed re-anchors it there.
std::atomic<double> pace_speed{1.0};
std::atomic<bool> pace_reanchor{false};
std::uint64_t pace_base_virtual = 0u;
void pace_to_real_time() {
    using Clock = std::chrono::steady_clock;
    if (pace_reanchor.exchange(false)) {
        pace_origin = Clock::now();
        pace_forgiven_us = 0;
        pace_base_virtual = virtual_us;
    }
    const double speed = pace_speed.load();
    const Clock::time_point &origin = pace_origin;
    std::int64_t &forgiven_us = pace_forgiven_us;
    const std::int64_t real_us =
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count() - forgiven_us;
    const std::int64_t ahead = static_cast<std::int64_t>(virtual_us) - static_cast<std::int64_t>(pace_base_virtual) -
                               static_cast<std::int64_t>(static_cast<double>(real_us) * speed);
    if (ahead > 2'000) {
        perf::Scope perf_scope(perf::PaceSleep);
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<std::int64_t>(ahead / speed)));
    }
    else if (ahead < -kMaxLagUs) forgiven_us += static_cast<std::int64_t>((-ahead - kMaxLagUs) / speed);
}

// Moves virtual time on and appends the handlers of the alarms now due,
// re-arming each for its next period.
// Clock diagnosis (2026-11-18, PSPRECOMP_PERF): which thread moves the virtual clock, how far and how often.
// One "[clock]" line every 2 real seconds: virtual vs real time, then per thread "name:calls x avg_us".
void note_clock_advance(std::uint64_t elapsed_us) {
    if (!perf::enabled()) return;
    struct Entry { std::string name; std::uint64_t total_us{}; std::uint32_t calls{}; };
    static std::map<std::int32_t, Entry> entries;
    static auto window = std::chrono::steady_clock::now();
    static std::uint64_t window_virtual = virtual_us;
    Entry &e = entries[psprecomp::runtime_thread_uid()];
    if (e.name.empty()) e.name = psprecomp::runtime_thread_name();
    e.total_us += elapsed_us;
    ++e.calls;
    const auto now = std::chrono::steady_clock::now();
    const double real_ms = std::chrono::duration<double, std::milli>(now - window).count();
    if (real_ms < 2000.0) return;
    std::cerr << "[clock] virtual=" << (virtual_us + elapsed_us - window_virtual) / 1000u << "ms real="
              << static_cast<std::uint64_t>(real_ms) << "ms |";
    for (auto &[uid, entry] : entries) {
        if (entry.calls == 0u) continue;
        std::cerr << ' ' << entry.name << ':' << entry.calls << "x" << entry.total_us / entry.calls << "us";
        entry.total_us = 0u;
        entry.calls = 0u;
    }
    std::cerr << '\n';
    window = now;
    window_virtual = virtual_us + elapsed_us;
}

void collect_due_alarms(std::uint64_t elapsed_us, std::vector<GuestCall> &calls) {
    note_clock_advance(elapsed_us);
    virtual_us += elapsed_us;
    if (real_time_pacing) pace_to_real_time();
    for (auto &[uid, alarm] : alarms) {
        if (alarm.due_us > virtual_us) continue;
        // An alarm handler is called as handler(common).
        calls.push_back(GuestCall{alarm.handler, alarm.common, 0u, 0u});
        if (diag_enabled()) std::cerr << "[intr] alarm uid=" << uid << " fires\n";
        alarm.due_us = virtual_us + alarm.interval_us;
    }
}

// Appends the enabled vblank sub-interrupt handlers and starts the next frame's period.
void collect_vblank_handlers(std::vector<GuestCall> &calls) {
    ++vblank_counter;   // the count moves at the start of vblank, before the handlers run
    for (auto &[k, record] : sub_interrupts) {
        if ((k >> 32u) != kVblankInterrupt || !record.enabled) continue;
        record.occurred = true;
        // A sub-interrupt handler is called as handler(sub_number, argument).
        calls.push_back(GuestCall{record.handler, static_cast<std::uint32_t>(k & 0xFFFFFFFFu), record.argument, 0u});
    }
    // Fixed 60 Hz grid (2026-11-18). The clock only moves in the steps the guest waits in. On BBS that is the
    // audio mixer's 11.6 ms buffers, and scheduling the next vblank 16.7 ms after *now* gave one vblank every two
    // steps (23.2 ms, so the game ran at 43 FPS). Keep the next one on the grid, so a late vblank does not push the
    // rest back. Resync only when more than 4 frames behind (e.g. after a long stall).
    next_vblank_us += kVblankUs;
    if (next_vblank_us + 4u * kVblankUs < virtual_us) next_vblank_us = virtual_us + kVblankUs;
}

} // namespace

void install_interrupts(psprecomp::Runtime &runtime) {
    sub_interrupts.clear();
    vblank_delivered.clear();
    alarms.clear();
    alarm_delivered.clear();
    virtual_us = 0u;
    next_vblank_us = kVblankUs;
    vblank_counter = 0u;
    install_guest_calls(runtime);
    const auto set_alarm = [](std::uint64_t delay_us, std::uint32_t handler, std::uint32_t common,
                              psprecomp::AllegrexContext &ctx) {
        if (handler == 0u) { ctx.set_gpr(2u, 0x800200D3u); return; }   // illegal address
        const std::int32_t uid = next_alarm_uid++;
        // A zero interval would fire on every delivery; a PSP alarm is at least one tick.
        const std::uint64_t interval = delay_us == 0u ? 1u : delay_us;
        alarms.emplace(uid, Alarm{virtual_us + delay_us, interval, handler, common});
        if (diag_enabled())
            std::cerr << "[intr] alarm uid=" << uid << " in=" << delay_us << "us handler="
                      << psprecomp::hex32(handler) << "\n";
        ctx.set_gpr(2u, static_cast<std::uint32_t>(uid));
    };
    runtime.register_hle("ThreadManForUser", 0x6652B8CAu,   // sceKernelSetAlarm(usec, handler, common)
        [set_alarm](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            set_alarm(ctx.gpr[4u], ctx.gpr[5u], ctx.gpr[6u], ctx);
        });
    runtime.register_hle("ThreadManForUser", 0xB2C25152u,   // sceKernelSetSysClockAlarm(SceKernelSysClock *, handler, common)
        [set_alarm](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (!rt.memory().contains(ctx.gpr[4u], 8u)) { ctx.set_gpr(2u, 0x800200D3u); return; }
            const std::uint64_t usec = rt.memory().load32(ctx.gpr[4u]) |
                                       (static_cast<std::uint64_t>(rt.memory().load32(ctx.gpr[4u] + 4u)) << 32u);
            set_alarm(usec, ctx.gpr[5u], ctx.gpr[6u], ctx);
        });
    runtime.register_hle("ThreadManForUser", 0x7E65B999u,   // sceKernelCancelAlarm(uid)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto uid = static_cast<std::int32_t>(ctx.gpr[4u]);
            ctx.set_gpr(2u, alarms.erase(uid) == 1u ? 0u : 0x800201A0u);   // unknown alarm id
        });
    runtime.register_hle("InterruptManager", 0xCA04A2B9u,   // sceKernelRegisterSubIntrHandler
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t interrupt_number = ctx.gpr[4u];
            const std::uint32_t sub_number = ctx.gpr[5u];
            const std::uint32_t handler = ctx.gpr[6u];
            const std::uint32_t argument = ctx.gpr[7u];
            if (interrupt_number >= 67u || handler == 0u) { ctx.set_gpr(2u, 0x80020064u); return; }
            const std::uint64_t k = key(interrupt_number, sub_number);
            if (sub_interrupts.contains(k)) { ctx.set_gpr(2u, 0x80020067u); return; }   // already present
            sub_interrupts.emplace(k, SubInterruptRecord{handler, argument, false, false});
            if (diag_enabled())
                std::cerr << "[intr] register int=" << interrupt_number << " sub=" << sub_number
                          << " handler=" << psprecomp::hex32(handler) << " arg=" << psprecomp::hex32(argument) << "\n";
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0xD61E6961u,   // sceKernelReleaseSubIntrHandler
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ctx.set_gpr(2u, sub_interrupts.erase(key(ctx.gpr[4u], ctx.gpr[5u])) == 1u ? 0u : 0x80020068u);
        });
    runtime.register_hle("InterruptManager", 0xFB8E22ECu,   // sceKernelEnableSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = true;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x8A389411u,   // sceKernelDisableSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = false;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x5CB5A78Bu,   // sceKernelSuspendSubIntr
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            if (ctx.gpr[6u] != 0u) {
                if (!rt.memory().contains(ctx.gpr[6u], 4u)) { ctx.set_gpr(2u, 0x800200D3u); return; }
                rt.memory().store32(ctx.gpr[6u], found->second.enabled ? 1u : 0u);
            }
            found->second.enabled = false;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0x7860E0DCu,   // sceKernelResumeSubIntr
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            if (found == sub_interrupts.end()) { ctx.set_gpr(2u, 0x80020068u); return; }
            found->second.enabled = ctx.gpr[6u] != 0u;
            ctx.set_gpr(2u, 0u);
        });
    runtime.register_hle("InterruptManager", 0xFC4374B8u,   // sceKernelIsSubInterruptOccurred
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto found = sub_interrupts.find(key(ctx.gpr[4u], ctx.gpr[5u]));
            ctx.set_gpr(2u, found != sub_interrupts.end() && found->second.occurred ? 1u : 0u);
        });
}

std::uint64_t vblank_count() { return vblank_counter; }
std::uint64_t next_vblank_time() { return next_vblank_us; }

void advance_clock_to(std::uint64_t us) {
    if (us <= virtual_us) return;
    note_clock_advance(us - virtual_us);
    virtual_us = us;
    if (real_time_pacing) pace_to_real_time();
}

bool deliver_vblank_now(psprecomp::AllegrexContext &ctx) {
    std::vector<GuestCall> calls;
    collect_due_alarms(0u, calls);
    collect_vblank_handlers(calls);
    if (calls.empty()) return false;
    const psprecomp::AllegrexContext resume = ctx;
    run_guest_calls(ctx, resume, std::move(calls));
    return true;
}
std::uint64_t virtual_time_us() { return virtual_us; }
void set_real_time_pacing(bool enabled) { real_time_pacing = enabled; }

bool deliver_vblank_interrupt(psprecomp::AllegrexContext &ctx) {
    const std::int32_t uid = psprecomp::runtime_thread_uid();
    if (vblank_delivered.erase(uid) != 0u) return false;   // second entry: handlers already ran
    std::vector<GuestCall> calls;
    collect_due_alarms(kVblankUs, calls);
    collect_vblank_handlers(calls);
    if (calls.empty()) return false;
    vblank_delivered.insert(uid);
    // Resume at the same import (ctx.pc is still the import wrapper's address),
    // so the vblank-wait HLE runs again and does the wait.
    const psprecomp::AllegrexContext resume = ctx;
    run_guest_calls(ctx, resume, std::move(calls));
    return true;
}

bool deliver_alarms(psprecomp::AllegrexContext &ctx, std::uint64_t elapsed_us) {
    const std::int32_t uid = psprecomp::runtime_thread_uid();
    if (alarm_delivered.erase(uid) != 0u) return false;    // second entry: handlers already ran
    std::vector<GuestCall> calls;
    collect_due_alarms(elapsed_us, calls);
    if (virtual_us >= next_vblank_us) collect_vblank_handlers(calls);   // (at most one frame's handlers per wait)
    if (calls.empty()) return false;
    alarm_delivered.insert(uid);
    const psprecomp::AllegrexContext resume = ctx;           // re-enter the same import
    run_guest_calls(ctx, resume, std::move(calls));
    return true;
}

// Save states (2026-11-18). On load the pacer is re-anchored so real time lines up with the restored clock.
void serialize_interrupt_state(StateIO &io) {
    io.section("interrupts");
    io(sub_interrupts);
    io(vblank_delivered);
    io(alarm_delivered);
    io(virtual_us);
    io(next_vblank_us);
    io(vblank_counter);
    io(alarms);
    io(next_alarm_uid);
    if (io.loading()) {
        pace_origin = std::chrono::steady_clock::now();
        pace_forgiven_us = 0;
        pace_base_virtual = virtual_us;
    }
}

void set_game_speed(double speed) {
    if (!(speed >= 0.25 && speed <= 16.0)) speed = 1.0;
    if (speed == pace_speed.load()) return;
    pace_speed.store(speed);
    pace_reanchor.store(true);   // the game thread re-anchors the pacer on its next step
}

double game_speed() { return pace_speed.load(); }

} // namespace psphost
