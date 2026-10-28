# bringup tools

PowerShell tools for the build → run → diagnose loop on per-game bring-up hosts. They
expect the workspace layout: this repo next to the game repos (`mgs-peace-walker\`,
`kh-bbs\`) and a local, git-ignored `extracted\<Game>\` folder with the game data.
The workspace root is the folder above `psp-native-runtime`.

Call them through the workspace-root launcher `psp.ps1`:

| Command | Script |
|---|---|
| `.\psp.ps1 -Game pw -Stage regen\|build\|run\|all [-Trace] [-Env @{..}] [-DryRun]` | `stage.ps1` |
| `.\psp.ps1 test -Game pw` | `test.ps1`: builds and runs `tests\scheduler_test.cpp` (real `thread_manager.cpp`, fake guest threads, frame dump); exit 0 = all PASS |
| `.\psp.ps1 loop [-Max 3] [-DryRun]` | `loop.ps1`: unattended; runs SESSION-PLAN.md sessions back to back, one fresh `claude -p` conversation each; stops on no progress, NEEDS REVIEW or an error |
| `.\psp.ps1 session [-Game pw]` | `session.ps1`: no -Game = the next SESSION-PLAN.md session + its game's brief |
| `.\psp.ps1 stop -Game pw` / `-Log <file>` | `stop.ps1` |
| `.\psp.ps1 hle <NID or name>` | `hle.ps1` |
| `.\psp.ps1 coverage -Game pw` | `coverage.ps1` |
| `.\psp.ps1 port -Game pw [-Library sceDisplay]` | `port.ps1`: missing imports VCS already implements, with `vcs_profile.cpp` lines; writes `logs\<game>\vcs-port.md` |
| `.\psp.ps1 lifted 0x0880A5DC -Game bbs` | `lifted.ps1`: is an address lifted, nearest labels, corpus mentions, what to fix |
| `.\psp.ps1 watch -Game pw` | `watch.ps1`: live log view for the human (VS Code task "PSP: watch pw" in the workspace `.vscode\tasks.json`). Refuses to run inside a Claude Code shell (`$env:CLAUDECODE`) because it never exits |
| `.\psp.ps1 help` | examples for all of them |

The launcher is just:
```powershell
$bringup = Join-Path $PSScriptRoot 'psp-native-runtime\bringup'
# first arg session|stop|hle|coverage|lifted|port|watch|loop|test -> that script, otherwise stage.ps1
```

Rules for changes:
- Full tool output goes to `logs\<game>\`; the console gets a short summary. Keep it that way:
  these are driven by a local model with a small context.
- Plain cmdlets, hashtables and arrays only. The work PC runs PowerShell in Constrained Language
  Mode (no `[pscustomobject]`, no .NET types, no `[Math]::`/`[IO.Path]::` calls).
- Never hard-code a drive letter. Paths come from `$PSScriptRoot`.
- The NID name lookup reads `references\gow-psp-recomp\re\out\psp_nids_ppsspp.json` at run time
  (GPL repo: read, never copied here), then `configs\nids.csv`.
- Adding a game: add it to `$games` in `stage.ps1` and `$PspGames` in `common.ps1`.
