# Credits & license provenance

Master attribution and license-provenance record for this workspace. It exists to
guarantee that when we publish a public git repo, (a) every non-original piece of
code is credited to its author, (b) each piece keeps the license its author required,
and (c) we never vendor copyleft or unlicensed *game content*.

Keep this file in the publishable repo root. Since 2026-10-23 the workspace root
(`J:\psp-recomp`) **is** the single project repository: the `PSPRecomp` framework and
profiles live inside it as a plain subdirectory (its own `.git` was moved to
`.git-preserved/PSPRecomp.git`), and every other repo we use is referenced, not
nested — see the pinned table at the end of this file.

## The rule (read before pulling any code)

Two separate things that "credit" must solve:

1. **Attribution.** MIT and BSD *require* you to keep the upstream copyright line and
   license text with the code. "Citing the repo in a docs page" is not enough by itself;
   the license text must ship with the file(s).
2. **Copyleft.** GPL has stronger obligations than attribution: for a distributed
   combined program, the GPL parts (and the parts they combine with) must honor GPL.
   LGPL parts may stay shared-object/linked and remain LGPL. This is the real
   "will someone be mad" risk, and our own `PSPRecomp` fork is **MIT**, so we must be
   deliberate.

Standing convention — apply at pull time:

- **We re-implement the *pattern* of copyleft/unlicensed code** and cite it here as an
  *implementation reference*. This is the default and keeps the published repo MIT-clean.
- **If we instead copy a file verbatim**, we keep its license header, add a one-line
  provenance note (`source: <repo> <path> — <license> — <date>`), record it in the
  pull log below, and ship the upstream `LICENSE` text under `licenses/`.
- **Game content is never our property to ship.** ROMs, ISOs/csos, decrypted ELFs,
  dumps, textures, models, audio, generated-from-dump code: local only. If a public
  repo is ever made, the player supplies their own copy (this matches how the reference
  ports are distributed).

## Reference repos — what we may do with each

| Repo (local path) | Upstream | License | Class | Allowed use |
|---|---|---|---|---|
| `sp00nznet-psprecomp` | `github.com/sp00nznet/psprecomp` *(confirm canonical URL)* | **MIT** | Permissive | ✅ Copy w/ attribution + `LICENSE` text |
| `gow-gos-pc` | `github.com/arnaldolima1/gow-ghost-of-sparta-pc` | **MIT** | Permissive | ✅ Copy w/ attribution + `LICENSE` text |
| `lcs-recomp` | `github.com/elmasas/lcs-recomp` | **MIT** | Permissive | ✅ Copy w/ attribution + `LICENSE` text |
| `tagforce-recomp` | `github.com/.../tagforce-recomp` *(confirm URL)* | **MIT** | Permissive | ✅ Copy w/ attribution + `LICENSE` text |
| `third-birthday-recomp` | `github.com/AljandrOrtega/PSP-recompilation-project` | **GPL-2.0-or-later** | **Copyleft** | ⚠️ Re-implement pattern (default); verbatim only as a clearly GPL-separated module + license text + source offer |
| `gow-psp-recomp` | `github.com/DrummingBird1/gow-psp-recomp` | **GPL-3.0** | **Copyleft** | ⚠️ Re-implement pattern (default); verbatim only as a clearly GPL-separated module + license text |
| `daxter-recompiled` | `github.com/anthonyhfm/daxter-recompiled` | **GPL-3.0** | **Copyleft** | ⚠️ Re-implement pattern (default) |
| `daxter-psp-decomp` | `github.com/anthonyhfm/...` | **GPL-3.0** | **Copyleft** | ⚠️ Re-implement pattern (default) |
| `pspdecrypt` | *(no self URL in docs; PPSSPP-derived)* | **GPL-3.0** | **Copyleft** | ⚠️ Re-implement / decrypt knowledge only |
| `psp2i-recomp` | `github.com/zmbkilla/PSP2I_Recomp` | **no top-level LICENSE** | **Unlicensed** | 🚫 **Reference only — do NOT copy verbatim.** Read as design inspiration. |

Notes:

- **`PSPRecomp` (our fork) = MIT** (`PSPRecomp/LICENSE`, "2026 PSPRecomp contributors").
  That is the license of the repo we are most likely to publish.
- `psp2i-recomp` has per-file license claims but **no repo-level LICENSE**; treat as
  read-only reference until a proper upstream license is confirmed.
- "Copyleft" rows: copying one GPL file verbatim into an otherwise-MIT repo does not
  *force* the whole repo to GPL, **but** it obligates us to distribute that file (and any
  combined program it is part of) under GPL, with source. To keep a single, clean,
  MIT-published repo, re-implement from those references instead of vendoring them.

## Pull log (append a line every time code is taken)

Format: `YYYY-MM-DD | file | source repo + path | license | copied-verbatim | how (copied / re-implemented) | notes`

| Date | File(s) in our code | Source (repo + path) | License | Verbatim? | Mode | Notes |
|---|---|---|---|---|---|---|
| 2026-11-18 | `profiles/vcs/host/texture_replacer.{hpp,cpp}` (texture-pack keys, "quick" hash, CLUT hash, `[hashranges]`, wildcard lookup order) | PPSSPP (`github.com/hrydgard/ppsspp`) → `GPU/Common/TextureReplacer.cpp`, `TextureCacheCommon.cpp`, `TextureDecoder.cpp` (`StableQuickTexHash`) | **GPL-2.0+** | no | **re-implemented** | Compatibility with PPSSPP `textures.ini` packs (`hash = quick`) needs the same key: behaviour and constants re-implemented from a written description, no code copied. XXH32 written from the public xxHash spec (BSD-2). Credit: PPSSPP team. |
| 2026-11-18 | `third_party/stb/stb_image.h` (v2.30) | stb (`github.com/nothings/stb`) | MIT / public domain (dual) | **yes** | copied | PNG decoding for texture packs. License text is at the end of the file. |
| 2026-11-16 | `profiles/vcs/host/ge_gpu_backend_vulkan.cpp` (`find_texture_target`, PSP-pixel canvas for render targets) | `portable-ops-native` (PortableKit) → `portablekit/host/gpu/vulkan_renderer.cpp` (`find_framebuffer_texture`) @ `dc20a3e` | MIT | no | re-implemented | Render targets on one 480x272 PSP-pixel canvas; a texture inside a buffer samples its rectangle. Credit: Portable Ops Native contributors. `licenses/portable-ops-native-LICENSE`, `licenses/PortableKit-LICENSE`. |
| 2026-11-16 | `src/runtime.cpp` (`set_runtime_missing_function_hook`, `unregister_functions`) | `portable-ops-native` (PortableKit) → `docs/ARCHITECTURE.md` "Code that changes at run time" @ `dc20a3e` | MIT | no | re-implemented | Overlay-swap levers, same names and roles. |
| 2026-11-16 | BBS repo `host/movie_skip.cpp` | `portable-ops-native` (PortableKit) → `portablekit/host/hle/hle_mpeg.cpp` (`register_movie_skip`) @ `dc20a3e` | MIT | no | re-implemented | Movie skip without a decoder ("no data" from the stream calls). |
| 2026-11-18 | BBS repo `host/movie_player.cpp`, `host/movie_demux.hpp` (sceMpeg playback: ring-buffer Put/callback flow, SceMpegAu/ring-buffer/AVC detail layouts, AvcCsc, PSMF private-stream ATRAC sub-header and 0x0F 0xD0 frame header) | PPSSPP (`github.com/hrydgard/ppsspp`) → `Core/HLE/sceMpeg.cpp`, `Core/HW/MpegDemux.cpp` | **GPL-2.0+** | no | **re-implemented** | Call behaviour and struct layouts from PPSSPP's documented behaviour; demuxer written from the MPEG-2 PS / H.264 Annex B specs; video decoded by the platform (AMediaCodec), audio by at3_standalone (LGPL, already in the BBS repo). No code copied. Credit: PPSSPP team. |
| 2026-11-16 | `profiles/vcs/host/ge_gpu_backend_vulkan.cpp`, `profiles/vcs/host/vulkan/{ge,present}.{vert,frag}`, `profiles/vcs/host/vulkan/embed_spirv.cmake` | `lcs-recomp` → `lcs/host/ge_gpu_backend_vulkan.cpp`, `lcs/host/vulkan/*` (commit `1132a76`) | MIT ("2026 PSPRecomp contributors") | **yes**, then adapted | copied | The Vulkan GE backend. Adapted to the vcs profile: vcs config/log names, no SDL (surface from the native HWND/ANativeWindow), one-argument `set_display_framebuffer`, overlay menu/FPS stand-ins, widescreen math from our DX12 backend. Provenance note at the top of the file; license text in `licenses/lcs-recomp-LICENSE`. `vulkan/embed_spirv.py` is ours (same output via glslc). |
| 2026-10-22 | `loopproof.exe`, `loopproof/lib/psprecomp.lib`, `loopproof/lib/allegrexrecomp.exe`, `loopproof/main.c` (runtime contract) | `sp00nznet-psprecomp` → `build/Release/psprecomp.lib`, `build/tools/allegrexrecomp/Release/allegrexrecomp.exe`, `include/psprecomp/*.hpp` | MIT (sp00nznet) | **binary/runtime used; `main.c` is ours** | used-as-dependency | Loop-proof toolchain. `psprecomp.lib` is the actual runtime we link; credit "sp00nznet psprecomp (MIT)" + ship its `LICENSE` text in `licenses/` if `loopproof/` is ever distributed/published. `allegrexrecomp` recompiler binary likewise MIT. |
| — | (none yet) | `third-birthday-recomp/runtime/src/rt/{sched.c, hle.c, recomp.h}` | GPL-2.0-or-later | no | **reference only** | Model for the PSP cooperative thread scheduler + HLE dispatch already implemented in OUR MIT runtime as an **independent re-implementation** (see next section). Not copied. |
| — | (none yet) | `gow-psp-recomp/runtime/{rt_fiber.c, rt_thread.c, rt_coro.c}` | GPL-3.0 | no | **reference only** | Second model for the cooperative/fiber PSP thread design. Not copied. |

## Active decision — the thread scheduler (immediate next task)

The PW bring-up halts at `ThreadManForUser::sceKernelCreateThread` (`0x446D8DE6`). The
proven designs for the cooperative PSP scheduler live in **GPL-2.0** (`third-birthday`
`sched.c`: Windows fibers, `SR_YIELD` at entry/back-edges, longjmp HLE boundary,
timesliced) and **GPL-3.0** (`gow` `rt_fiber.c`/`rt_thread.c`: `ConvertThreadToFiber` /
`CreateFiberEx` / `SwitchToFiber`, ucontext fallback).

**Chosen path: re-implement the pattern in our own MIT runtime; do not vendor either
GPL file.** Cite both here as implementation references (done, in the pull log). This:

- keeps the published repo MIT-clean (no copyleft contamination),
- matches our actual stack (the `PSPRecomp` C++ `Runtime`, not a C `CpuState`/fiber
  global),
- and is independently defensible (we are implementing a design, not a copy).

If, for any specific handler, a *verbatim* copy later becomes the right call, it goes in
a clearly separated module carrying its upstream license **and** header, is logged in the
pull log with `Verbatim? = yes`, and its `LICENSE` text is added to `licenses/`.

**Status (2026-10-22):** the cooperative thread scheduler and the KJFS message-pipe HLE handlers
are now implemented in our own MIT `PSPRecomp` runtime. They are an **independent re-implementation
of the pattern** seen in the GPL references above (`third-birthday` `sched.c`, `gow`
`rt_fiber.c`/`rt_thread.c`); nothing was copied verbatim. The Phase A fix for the `STAGEDAT.PDT`
message-pipe-receive deadlock — the host RECEIVE HLE handlers now return the received byte count
into the import-wrapper result slot and `v0` — is likewise our own re-implementation, not copied
GPL code. The GPL files are cited here as implementation references only, per the pull log.

## Licenses dir (create on first vendor)

Create `licenses/<Repo>-LICENSE.txt` holding the exact upstream license text the first
time we vendor from a repo. Currently only **sp00nznet (MIT)** is actually used in code,
so add `licenses/sp00nznet-PSPRECOMP-MIT.txt` when `loopproof/` is prepared for
distribution. Game-content exclusion is enforced by `.gitignore`, not by this file.

## Referenced repositories (pinned) — local-only, not part of this repo

All repos below are cloned under `J:\psp-recomp\` (git-ignored; see `.gitignore`) and
are **referenced by URL + pinned commit**, not nested into this repository. Re-clone
at the pinned commit if the local copies are ever deleted. Pins recorded 2026-10-23.

| Local path | Upstream URL | Pinned commit | Role here |
|---|---|---|---|
| `PSPRecomp/` (in-repo subdir) | `https://github.com/jessicanataliagta/PSPRecomp.git` | `f6e7d41` (HEAD at absorption) | **Fork base we build on (MIT).** Sources absorbed into this repo; original `.git` preserved at `.git-preserved/PSPRecomp.git`. |
| `RemasteredControls/` | `https://github.com/TheOfficialFloW/RemasteredControls.git` | `a5b75af` | Second-stick camera patch behavior (GPL-3.0+) — re-implement natively, never vendor. |
| `references/sp00nznet-psprecomp/` | `https://github.com/sp00nznet/psprecomp.git` | `caca759` | MIT runtime + `allegrexrecomp` tool (linked by `loopproof/`). |
| `references/third-birthday-recomp/` | `https://github.com/BasedYuki/the-3rd-birthday-recomp.git` | `28bd85a` | GPL-2.0+ design reference (scheduler/HLE/GE). |
| `references/gow-psp-recomp/` | `https://github.com/DrummingBird1/gow-psp-recomp.git` | `ef886b0` | GPL-3.0 design reference (threads, GE/VFPU, HLE). |
| `references/psp2i-recomp/` | `https://github.com/zmbkilla/PSP2I_Recomp.git` | `1ac1e52` | Unlicensed — design inspiration only. |
| `references/gow-gos-pc/` | `https://github.com/arnaldolima1/gow-ghost-of-sparta-pc.git` | `0704a8d` | MIT reference (GoW: Ghost of Sparta PC). |
| `references/lcs-recomp/` | `https://github.com/elmasas/lcs-recomp.git` | `1132a76` | MIT reference. |
| `references/tagforce-recomp/` | `https://github.com/artknighty/tagforcerecomp-preview.git` | `b245bc0` | MIT reference. |
| `references/sw-renegade-squadron/` | `https://github.com/GTTeancum/StarWars-RenegadeSquadron-PC.git` | `3a27c97` | Reference (SW: Renegade Squadron PC). |
| `references/daxter-psp-decomp/` | `https://github.com/llesieur99/daxter-psp-decomp.git` | `1175478` | GPL reference (Daxter decomp). |
| `references/daxter-recompiled/` | `https://github.com/anthonyhfm/daxter-recompiled.git` | `c0c8cc0` | GPL reference (Daxter recompiled). |
| `references/pspdecrypt/` | `https://github.com/John-K/pspdecrypt` | `c156627` | GPL. `tools/pspdec` (pspdec, pgddec) **links its libkirk/PrxDecrypter at build time**: local-only decryption tools for game files, never shipped and never linked into a runtime or game exe. Their output (decrypted EBOOT, decrypted PGD data) stays in `extracted/`. |
| `references/portable-ops-native/` (+ `portablekit/` submodule) | `https://github.com/zexk/portable-ops-native` (PortableKit: `https://github.com/zexk/PortableKit`) | `dc20a3e` (PortableKit `e10a3db`) | MIT reference (MGS Portable Ops static recomp; Vulkan/SDL3; Kojima PSP engine family, audio HLE). Approaches re-implemented (see pull log, 2026-11-16); its Vulkan renderer is being adopted for BBS. |
| *(not cloned)* OpenKH | `https://github.com/OpenKH/OpenKh`, docs `https://openkh.dev/bbs/` | – | Kingdom Hearts file-format documentation (Birth by Sleep). Reference only. |
| *(idea only)* RemasteredControls `KingdomHearts/main.c` | `https://github.com/TheOfficialFloW/RemasteredControls` | – | GPL-3.0+. BBS right-stick camera (2026-11-18): the idea (force the "L held" + control-type-B camera path, feed the right stick to the two stick getters) is re-implemented natively as `[bbs-camera-mod]` hooks in `kh-bbs/host/main.cpp` + generated units 0039/0048. No code copied. |
