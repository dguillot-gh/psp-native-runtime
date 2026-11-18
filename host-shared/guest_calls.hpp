#pragma once

// Running guest functions from an HLE, the way the PSP runs interrupt handlers
// and GE callbacks: on the current thread, from its saved context (same SP and
// registers), with a0-a2 set and ra = 0x4. When one returns to 0x4 the next
// starts, and after the last the thread continues from `resume`. Each call
// starts from `resume` again, so one handler can't leak registers into the next
// (VCS vcs_profile.cpp 3363-3422, 5095-5125). A handler may block; the chain is
// per PSP thread and continues when that thread runs again.

#include "psprecomp/runtime.hpp"

#include <cstdint>
#include <vector>

namespace psphost {

struct GuestCall {
    std::uint32_t function{};
    std::uint32_t a0{};
    std::uint32_t a1{};
    std::uint32_t a2{};
};

// Registers the return trampoline at guest address 0x4 (idempotent).
void install_guest_calls(psprecomp::Runtime &runtime);

// Starts `calls` on the current thread; `ctx` becomes the first call. With no
// calls, ctx = resume. If this thread is already inside a chain, the calls are
// appended to it and ctx = resume at once.
void run_guest_calls(psprecomp::AllegrexContext &ctx, const psprecomp::AllegrexContext &resume,
                     std::vector<GuestCall> calls);

[[nodiscard]] std::uint64_t guest_calls_run() noexcept;

// True while the current PSP thread runs a guest-call chain (an interrupt
// handler, alarm or GE callback). A PSP runs those to completion: a thread they
// wake must not preempt them (BBS, 2026-11-16: the vblank handler's
// WakeupThread(FlipThread) switched away mid-handler; its tail ran a frame
// later and cleared the next frame's flip request, so FlipSema was never signalled).
[[nodiscard]] bool in_guest_calls() noexcept;

class StateIO;
// Save states: in-flight guest call chains (both directions).
void serialize_guest_call_state(StateIO &io);

} // namespace psphost
