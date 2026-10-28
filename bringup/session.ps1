<#
.SYNOPSIS
  Start-of-session brief for one game: where it stopped, what changed, what's next.

.DESCRIPTION
  Prints, in one short screen:
    - the "Current" section(s) of the game's NOTES.md
    - the last psp.ps1 summary (logs\<game>\summary.md)
    - the last 5 rows of logs\<game>\history.tsv
    - git state of the game repo and psp-native-runtime (uncommitted files, last commits)
  Run it first; then read only what it points to.

  With no -Game it starts with the session to do now (the first "## [ ]" in SESSION-PLAN.md,
  printed in full) and picks the game from its title.

.EXAMPLE
  .\psp.ps1 session            # start of every conversation: the session to do now + its game
  .\psp.ps1 session -Game pw
#>
[CmdletBinding()]
param([ValidateSet('pw', 'bbs', '')][string] $Game = '')
. "$PSScriptRoot\common.ps1"

# The session to do now: the first "## [ ]" heading of SESSION-PLAN.md, up to the next heading.
$plan = Join-Path $PspRoot 'SESSION-PLAN.md'
$next = $null; $body = @()
if (Test-Path -LiteralPath $plan) {
    foreach ($l in Get-Content -LiteralPath $plan) {
        if ($l -like '## *') {
            if ($next) { break }
            if ($l -match '^## \[ \] ') { $next = $l -replace '^## \[ \] ', '' }
            continue
        }
        if ($next) { $body += $l }
    }
}
if (-not $Game) {
    if (-not $next) { Write-Host 'All sessions in SESSION-PLAN.md are marked [x]. Nothing to do: tell the user.'; exit 0 }
    Write-Host "# DO NOW: $next"
    Write-Host '(First session in SESSION-PLAN.md not marked [x]. This is a new conversation: start it now,'
    Write-Host ' without asking. Stop after this one session.)'
    $body | ForEach-Object { Write-Host $_ }
    $title = ($next -split ':', 2)[0]
    if ($title -match '\bPW\b') { $Game = 'pw' } elseif ($title -match '\bBBS\b') { $Game = 'bbs' } else { $Game = 'pw' }
    Write-Host "`n(brief for $Game below; for the other game: .\psp.ps1 session -Game $(if ($Game -eq 'pw') { 'bbs' } else { 'pw' }))`n"
}
$g = Get-PspGame $Game
Write-Host "# $($g.Name) - session brief $(Get-Date -Format 'yyyy-MM-dd HH:mm')"

# NOTES.md: every "## Current..." / "## Lead..." section, up to the next "## ".
$notes = Join-Path $g.Dir 'NOTES.md'
if (Test-Path -LiteralPath $notes) {
    $printing = $false
    foreach ($l in Get-Content -LiteralPath $notes) {
        if ($l -like '## *') { $printing = ($l -match '^## (Current|Lead|Next)') }
        if ($printing) { Write-Host $l }
    }
} else { Write-Host "(no $(Get-RelPath $notes))" }

Write-Host "`n## Last psp.ps1 summary"
$summary = Join-Path $g.Logs 'summary.md'
if (Test-Path -LiteralPath $summary) {
    Write-Host "($(Get-RelPath $summary), $((Get-Item -LiteralPath $summary).LastWriteTime.ToString('yyyy-MM-dd HH:mm')))"
    Get-Content -LiteralPath $summary | Select-Object -First 30 | ForEach-Object { Write-Host "  $_" }
} else { Write-Host "  none yet. Start with: .\psp.ps1 -Game $Game -Stage build" }

Write-Host "`n## History (last 5)"
$history = Join-Path $g.Logs 'history.tsv'
if (Test-Path -LiteralPath $history) { Get-Content -LiteralPath $history | Select-Object -Skip 1 | Select-Object -Last 5 | ForEach-Object { Write-Host "  $_" } }
else { Write-Host '  none yet' }

# Git stays one line per repo on purpose: it's bookkeeping, and a long file list
# pulls the agent into committing before doing the actual work.
Write-Host "`n## Git (info only; commit after a step's work, not first)"
foreach ($repo in @($g.Dir, $PspRuntime)) {
    $safe = "safe.directory=$($repo -replace '\\', '/')"
    $name = Split-Path -Leaf $repo
    if (-not (Test-Path -LiteralPath (Join-Path $repo '.git'))) { Write-Host "  $name - not a git repo"; continue }
    $changed = @(git -C $repo -c $safe status --short 2>$null)
    $last = git -C $repo -c $safe log --oneline -1 2>$null
    Write-Host "  $name - $($changed.Count) uncommitted file(s); last commit: $last"
}

# Next session from the plan - the plan, not this brief, says what to do.
Write-Host "`n## Session to do now (SESSION-PLAN.md)"
if ($next) { Write-Host "  $next" } else { Write-Host '  all sessions marked [x]' }

Write-Host "`n## Tools"
Write-Host "  .\psp.ps1 -Game $Game -Stage build|run [-Trace]   build / run, short summary"
Write-Host "  .\psp.ps1 stop -Game $Game                    lines leading to the last stop"
Write-Host "  .\psp.ps1 hle <NID or name>                  everything about one import"
Write-Host "  .\psp.ps1 coverage -Game $Game                handled vs missing imports"
Write-Host "  .\psp.ps1 port -Game $Game                    missing imports VCS already has (copy those)"
Write-Host "  .\psp.ps1 lifted <addr> -Game $Game          is an address lifted (UNLIFTED CODE stops)"
Write-Host "  End of session: update $(Get-RelPath $notes) and commit in $(Split-Path -Leaf $g.Dir)."
