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

.EXAMPLE
  .\psp.ps1 session -Game pw
#>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game)
. "$PSScriptRoot\common.ps1"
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

# Next session from the plan (first "## [ ]" heading) - the plan, not this brief, says what to do.
$plan = Join-Path $PspRoot 'SESSION-PLAN.md'
if (Test-Path -LiteralPath $plan) {
    $next = Select-String -LiteralPath $plan -Pattern '^## \[ \] ' | Select-Object -First 1
    Write-Host "`n## Next session (SESSION-PLAN.md)"
    if ($next) { Write-Host "  $($next.Line -replace '^## \[ \] ', '')" } else { Write-Host '  all sessions marked [x]' }
}

Write-Host "`n## Tools"
Write-Host "  .\psp.ps1 -Game $Game -Stage build|run [-Trace]   build / run, short summary"
Write-Host "  .\psp.ps1 stop -Game $Game                    lines leading to the last stop"
Write-Host "  .\psp.ps1 hle <NID or name>                  everything about one import"
Write-Host "  .\psp.ps1 coverage -Game $Game                handled vs missing imports"
Write-Host "  .\psp.ps1 port -Game $Game                    missing imports VCS already has (copy those)"
Write-Host "  .\psp.ps1 lifted <addr> -Game $Game          is an address lifted (UNLIFTED CODE stops)"
Write-Host "  End of session: update $(Get-RelPath $notes) and commit in $(Split-Path -Leaf $g.Dir)."
