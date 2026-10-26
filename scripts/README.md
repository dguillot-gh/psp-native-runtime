> **Not used (noted 2026-10-26).** These scripts expect a `games\<id>\game.json` setup and the generic `bringup` profile, which was never set up. The working pipeline is `bringup\` (run it as `.\psp.ps1` from the workspace root); see `bringup\README.md`. (The `bringup` CMake profile named above is a different thing.)

# PSP game pipeline

These PowerShell scripts automate per-game analysis, automatic recompilation, a native diagnostic host build, and a bounded bring-up run. Console output is shown live and mirrored to `D:\psp-recomp\logs\<game-id>\latest.log`; timestamped logs are kept alongside it. `WATCH-LOGS.ps1` tails a game's current log in another terminal.

The first harness is diagnostic. Reaching an unsupported PSP import is useful progress, but it does not mean the game is playable or ready for Android. PSP PRX patches in `D:\psp-recomp\RemasteredControls` are recorded with a SHA-256 reference. They require a native controller port before they affect a recompiled executable.

## Register a game

Use a decrypted ELF/EBOOT and extracted disc root. Example for Birth by Sleep (adjust the dump path to your machine):

```powershell
cd D:\psp-recomp\PSPRecomp
.\scripts\NEW-GAME.ps1 -GameId bbs -Name 'Kingdom Hearts Birth by Sleep' `
  -EbootPath 'C:\path\to\decrypted\EBOOT.ELF' `
  -DiscRoot 'D:\path\to\BBS\disc-files'
```

Then run the full pipeline:

```powershell
.\scripts\RUN-ALL.ps1 -GameId bbs
```

Or run one stage at a time with `1-ANALYZE.ps1`, `2-RECOMPILE.ps1`, `3-BUILD.ps1`, and `4-RUN.ps1`. Use `-DryRun` to print the planned commands without running native tools. Use `-MaxDispatch 1000000` to change the diagnostic instruction budget.

## Live logs

Open a second PowerShell window and run:

```powershell
.\scripts\WATCH-LOGS.ps1 -GameId bbs
```

Game configs and generated files live under `D:\psp-recomp\games\<game-id>`, outside the Git checkout. The source repository contains the reusable tooling and per-title host profile code.
