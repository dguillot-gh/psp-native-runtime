#pragma once

// GE (graphics engine) HLEs for the per-game bring-up hosts, shared by
// mgs-peace-walker and kh-bbs. Ported from profiles/vcs/host/vcs_profile.cpp
// (the synchronous path only: PSPRECOMP_GE_ASYNC is never used), see
// docs/ROADMAP-TO-VIDEO.md "Pre-mapped GE copy list".
//
// sceGeListEnQueue runs the whole display list inside the HLE call and draws
// through the VCS software rasterizer (ge_renderer.cpp) into guest VRAM. The
// game's GE signal/finish callbacks (sceGeSetCallback) then run as guest code
// on the calling thread, through a trampoline at guest address 0x4, before the
// HLE returns to the game.

#include "psprecomp/runtime.hpp"

#include <cstdint>
#include <functional>

namespace psphost {

struct GeDisplayOptions {
    // Compiled SDK version (sceKernelSetCompiledSdkVersion). Callbacks get the
    // list's next PC as a third argument only above 0x02000010, like the PSP.
    std::function<std::uint32_t()> compiled_sdk_version;
};

// Registers every sceGe_user HLE and the callback trampoline at 0x4, and resets
// the GE state. Call once after the runtime is created, after any older GE
// registrations (a later register_hle for the same NID replaces the earlier one).
void install_ge_display(psprecomp::Runtime &runtime, GeDisplayOptions options);

// Counters for logs and tests.
struct GeDisplayStats {
    std::uint64_t lists_enqueued{};
    std::uint64_t lists_completed{};
    std::uint64_t commands{};
    std::uint64_t primitives{};
    std::uint64_t callbacks_run{};
};
[[nodiscard]] const GeDisplayStats &ge_display_stats() noexcept;

// Call from sceDisplaySetFrameBuf (once per displayed frame). No-op unless a GPU
// GE backend (Vulkan/DX12) is active. Then it tells the backend which buffer is
// displayed, finishes the GPU frame (as vcs_profile.cpp does at vblank) and, when
// the backend does not present to a window itself (CPU readback), writes the
// readback into guest VRAM at `frame_buffer` in its PSP format/stride, scaled
// to 480x272, and offers it to the frame dump. Without this the GPU picture never
// reached guest VRAM and every dump was black (BBS, 2026-11-16).
void ge_display_present_gpu_frame(psprecomp::Runtime &runtime, std::uint32_t frame_buffer,
                                  std::uint32_t stride, std::uint32_t pixel_format, std::uint64_t vblank);

class StateIO;
// Save states: GE state, display lists, callbacks (both directions).
void serialize_ge_display_state(StateIO &io);

} // namespace psphost
