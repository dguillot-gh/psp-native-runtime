#pragma once

// InterruptManager HLEs (sub-interrupt handlers) for the per-game hosts, the
// sceKernelSetAlarm family, and the one interrupt bring-up delivers: vblank
// (interrupt 30). Copied from both
// games' main.cpp, which came from vcs_profile.cpp 1285-1294, 6739-6803.

#include "psprecomp/runtime.hpp"

namespace psphost {

constexpr std::uint32_t kVblankInterrupt = 30u;

// Registers sceKernelRegisterSubIntrHandler & co. Also installs the 0x4 guest-call trampoline.
void install_interrupts(psprecomp::Runtime &runtime);

// Call at the start of a vblank-wait HLE. Returns true when it started the
// enabled vblank handlers as guest code: the HLE must return at once. The
// handlers resume the thread at the same import, so the HLE runs a second
// time, and then this returns false: count the frame and wait as usual.
// (PW's frame limiter waits for a counter its vblank handler increments.)
bool deliver_vblank_interrupt(psprecomp::AllegrexContext &ctx);

// Call at the start of a wait HLE that knows how long it lasts (DelayThread,
// blocking audio output): virtual time moves on by elapsed_us, and due alarm
// handlers (sceKernelSetAlarm, also run on vblank deliveries) start as guest
// code. Same contract as above: true = return at once, the import runs again,
// and the second time this returns false.
bool deliver_alarms(psprecomp::AllegrexContext &ctx, std::uint64_t elapsed_us);

// Vblanks delivered so far, for sceDisplayGetVcount: counts the virtual-clock
// vblanks too, not only the vblank-wait HLEs. BBS's vblank handler 0x0880919C
// compares GetVcount with the last flip's count and never woke FlipThread
// again while the count only moved on waits nobody made (2026-11-16).
std::uint64_t vblank_count();

// The virtual clock (microseconds) that alarms and vblanks follow: the audio
// output schedules guest buffers on it (audio_output_submit/advance).
std::uint64_t virtual_time_us();

// Keeps the virtual clock from running ahead of real time (the host thread
// sleeps the difference). Off by default; BBS turns it on.
void set_real_time_pacing(bool enabled);
// Fast-forward (2026-12-01): with pacing on, the virtual clock runs `speed` times real time (1 = normal; the game
// runs as fast as the device allows when it can't keep up). Safe to call from any thread.
void set_game_speed(double speed);
double game_speed();

// Timed waits (2026-11-18, BBS movies). A waiting thread no longer pushes the clock forward by its whole wait the
// moment it starts waiting (that summed every thread's waits: four movie threads ran at a quarter speed). Instead
// the scheduler parks it until a wake time and, when no thread can run, moves the clock to the earliest wake.
// advance_clock_to moves the clock (paced to real time); due alarms and vblanks then go out on the next wait.
void advance_clock_to(std::uint64_t us);
// When the next vblank is due on the virtual clock.
std::uint64_t next_vblank_time();
// Starts a vblank now (count, handlers) plus any due alarms, on the current thread, resuming at ctx afterwards.
// Returns false when there was nothing to run.
bool deliver_vblank_now(psprecomp::AllegrexContext &ctx);

class StateIO;
// Save states: vblank/alarm/sub-interrupt state and the virtual clock (both directions).
void serialize_interrupt_state(StateIO &io);

} // namespace psphost
