# Roadmap: from "boots" to a picture (and then sound)

Written 2026-10-28 on the work PC. It's for the local model doing the work at home: one phase at a
time, each with a clear "done when". The current phase and its state live in each game's NOTES.md.

## How the reference projects got to video (and what we were missing)

- `references\sw-renegade-squadron` (MIT, same "PSPRecomp contributors" as our fork) brought a
  second game up on this framework. It **didn't write a renderer or most of its HLEs**. Its
  `profiles\renegade\CMakeLists.txt` compiles VCS's host files **unchanged from `../vcs/host`**
  (`ge_renderer`, `framebuffer_capture`, `vcs_config`, ... see its `foreach(name ...)` list). Its
  `host\psp_services.cpp` is close to a copy of `vcs_profile.cpp` (the GE handlers sit at nearly
  the same lines), adapted for the game. On top it adds `display_sdl.cpp` (851 lines: SDL window
  showing the PSP framebuffer) and `audio_sdl.cpp` (55 lines).
- Its **default renderer is the CPU software rasterizer** (`ge_renderer.cpp`) drawing into
  guest VRAM. DX12 came much later as an option (`GPU-RENDERING.md`).
- **We've been writing HLEs one at a time.** VCS (`psp-native-runtime\profiles\vcs\host\vcs_profile.cpp`,
  MIT, our repo) registers 213 NIDs. Of each game's missing non-network imports (2026-10-28):
  - **PW:** VCS already has **49 of 101**: all of sceDisplay, 6/8 GE, 15/18 ThreadMan,
    sceSuspendForUser, InterruptManager, sceCtrl.
  - **BBS:** VCS already has **102 of 180**: sceMpeg 22/29, sceSasCore 21/27, sceAudio 11/13,
    GE 9/11, all of sceDisplay.
  - **Rule from now on:** for any missing HLE, check `vcs_profile.cpp` first
    (`.\psp.ps1 hle <NID>` shows the VCS excerpt) and **copy it**. Write one from scratch only
    when VCS has none.

### The one real adaptation: threads and callbacks

VCS has its own thread table and scheduler (`thread_table`, `activate_next_thread`, `enqueue_continuation`,
`GuestCallbackInvocation`) inside `vcs_profile.cpp`. Our games use their own `host\thread_manager.cpp`.
Most HLEs don't care. The ones that block, wake or run guest callbacks do: GE list callbacks, vblank
waits, audio output waits. When copying those, replace VCS's thread calls with ours: BBS's
`delay_yield` / event-flag sleep pattern ("re-enter the import on wake"). Leave guest callbacks out
at first (see Phase 2).

## Phases

### Phase 0: boot through the init chain (in progress)
- PW: GE shim + display/ctrl handlers (`mgs-peace-walker\NOTES.md`, review 10/28).
- BBS: PGD archives decrypted, loader finishes, main thread leaves its wait loop (`kh-bbs\NOTES.md`).
- **Done when:** the game calls `sceDisplaySetFrameBuf` and then `sceDisplayWaitVblankStart*`
  in a loop: it's in its frame loop.

### Phase 1: first picture with no renderer: frame dumps
- Add `psp-native-runtime\profiles\vcs\host\framebuffer_capture.cpp` to the game's CMake sources
  (with that folder as an include dir). It only needs `psprecomp/common.hpp`. Its own comment calls it
  "a bring-up backend ... before a native window/render backend is introduced".
- `sceDisplaySetFrameBuf` (0x289D82FE: topaddr a0, buffer width a1, pixel format a2, sync a3) stores
  the four values. In the vblank-wait handler, build
  `FramebufferDescription{address, 480, 272, buffer_width, pixel_format}` and call
  `capture_frame_if_requested(rt.memory(), desc)`. That's what VCS does (`vcs_profile.cpp` ~7037-7044).
- Run with `-Env @{ PSPRECOMP_FRAME_DUMP_DIR = 'J:\psp-recomp\logs\<game>\frames'; PSPRECOMP_FRAME_DUMP_LIMIT = '60' }`.
  It writes PPM files for changed frames only.
- **Expect black or blank frames** while GE is still a shim; that's fine. Anything the CPU draws
  directly (some loading screens, movie frames once MPEG works) shows up. Correct size and
  no garbage = Phase 1 done.
- To look at a PPM: VS Code needs an extension, GIMP or IrfanView open them, or leave them for a
  work-PC review.

### Phase 2: real GE: port the VCS software rasterizer (the big one, 2-4 sessions)
1. **CMake:** mirror Renegade's list. Add these files from `profiles\vcs\host\` to the game's build:
   `ge_renderer framebuffer_capture vcs_config vcs_fps_overlay vcs_project2dfx vcs_project2dfx_lights
   vcs_runtime_log` (+ whatever the linker asks for next; Renegade also has `vcs_draw_distance_patch`,
   `vcs_media_decoder`, `vcs_hdr_post_dx12_stub`, `ge_gpu_backend_dx12`, `dx12_presenter`). Compile
   them unchanged. Build until it links; expect several rounds of "unresolved external" → add the file.
   Max 6 build cycles per session.
2. **HLEs:** move the GE block out of `vcs_profile.cpp` into a new `host\ge_display.cpp`:
   the registrations at ~6497-6760 (sceGe_user) and ~6805-7160 (sceDisplay, including `wait_vblank`
   at ~6903), plus the state they use: `GeCallbackTable` (~997), `GeListTable` (~1056),
   `DisplayState` (~1275), `enqueue_ge_display_list` (~4852) and the list-execution code it calls.
   **Leave `PSPRECOMP_GE_ASYNC` unset**: lists then execute synchronously inside the HLE call, with
   no worker thread to fit into our scheduler.
3. **Callbacks:** `append_ge_callback` (~3899) queues guest signal/finish callbacks for VCS's
   scheduler. First pass: don't run them. For PW's libgu, set the `SceGuSignal` event flag from
   the host on SIGNAL/FINISH instead (PW NOTES review 10/28). Proper guest callbacks are a later step.
4. Replace the Phase-0 GE shim with this. Keep Phase 1's frame dumps.
- **Done when:** a dumped frame shows something recognizable (a logo, a warning screen, a menu).
  Note: the first logos may be **movies** (PMF). Black there is expected until Phase 4.
- **Traps:** VCS-specific hooks inside `ge_renderer.cpp` read fixed VCS addresses: the camera at
  `0x08BC87E0` (~4204), the widescreen fix (~4817), project2dfx. They're guarded by `vcs_config`
  settings. Turn them off through config/env for our games, don't delete code. If a hook
  misbehaves, add a `#if` keyed to a compile definition, the way Renegade sets
  `RENEGADE_MATERIAL_AUDIT009` on `ge_renderer.cpp`.

### Phase 3: a window and 60 fps pacing
- VCS has `display_window.cpp` + `dx12_presenter.cpp` (Win32/DX12, our repo). Renegade used SDL
  instead (`display_sdl.cpp`). Use VCS's: it's already Windows-native, with no new dependency.
- Vblank must sleep to 16.67 ms per frame and yield to other threads.
- **Done when:** the game shows in a window at roughly the right speed.

### Phase 4: movies and sound
- **Movies:** `sceMpeg` / PSMF. VCS has 22/29 of BBS's MPEG NIDs plus `vcs_media_decoder.cpp`;
  Renegade has `psmf_services.cpp` and `movie_gpu_present.hpp`. PW probably loads its MPEG module at
  run time (`sceUtilityLoadModule`, 23 sceUtility imports missing); check what it loads when it gets there.
- **Sound:** VCS `audio_output.cpp` (sceAudio), sceSasCore 21/27 in VCS, sceAtrac3plus 0/9 (new).
  PW's sound lives in `sound3.prx`, whose imports `coverage` doesn't scan yet. Add it to the
  `$PspGames` import list in `bringup\common.ps1` when PW gets there.

### Phase 5: input, saves, the rest
- sceCtrl (VCS has it), sceUtility dialogs and savedata, sceLibFont (PW, 10 NIDs, none in VCS).
  Then the wishlist: the second-stick camera.

## Not now
- GPU (DX12) rendering, widescreen, higher resolution: after the software path shows correct frames.
- Network/ad hoc: never needed for single-player boot.
