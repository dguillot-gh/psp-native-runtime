#pragma once

// InterruptManager HLEs (sub-interrupt handlers) for the per-game hosts, and
// the one interrupt bring-up delivers: vblank (interrupt 30). Copied from both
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

} // namespace psphost
