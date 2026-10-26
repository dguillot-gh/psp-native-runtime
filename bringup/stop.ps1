<#
.SYNOPSIS
  The lines that led up to a run's stop, without the trace noise.

.DESCRIPTION
  Finds the last stop line in a run log ("Missing HLE import", "bring-up failed",
  "Runtime stopped", "deadlock", "outside PSP RAM") and prints the -Before lines
  that preceded it, plus the register dump after it.
  [dispatch] lines are dropped unless -Dispatch is given (they are most of a trace),
  and runs of identical lines are collapsed into one "(xN)" line.

.EXAMPLE
  .\psp.ps1 stop -Game pw                          # newest logs\pw\*-run.log
  .\psp.ps1 stop -Log logs\run-2026-10-23-io.txt   # any log file
  .\psp.ps1 stop -Game pw -Before 80 -Dispatch
  .\psp.ps1 stop -Game pw -Pattern 'kjfs-api'      # last match of your own pattern instead
#>
[CmdletBinding()]
param(
    [ValidateSet('pw', 'bbs')][string] $Game,
    [string] $Log,
    [int] $Before = 40,
    [int] $After = 12,
    [switch] $Dispatch,
    [string] $Pattern = 'Missing HLE import|bring-up failed|Runtime stopped|deadlock|outside PSP RAM'
)
. "$PSScriptRoot\common.ps1"
if (-not $Log) {
    if (-not $Game) { throw 'Give -Game pw|bbs or -Log <file>' }
    $latest = Get-LatestRunLog (Get-PspGame $Game)
    if (-not $latest) { throw "No logs\$Game\*-run.log yet. Run: .\psp.ps1 -Game $Game -Stage run" }
    $Log = $latest.FullName
}
if (-not (Test-Path -LiteralPath $Log)) { $Log = Join-Path $PspRoot $Log }
if (-not (Test-Path -LiteralPath $Log)) { throw "Log not found: $Log" }

$hit = Select-String -LiteralPath $Log -Pattern $Pattern | Select-Object -Last 1
if (-not $hit) { Write-Host "No line matches '$Pattern' in $(Get-RelPath $Log). Last lines:"; Get-Content -LiteralPath $Log -Tail 15; exit 1 }
$at = $hit.LineNumber
Write-Host "# $(Get-RelPath $Log)  line $at"
Write-Host "STOP: $($hit.Line.Trim())"

# Read a window big enough to still have -Before lines once [dispatch] lines are dropped.
$window = if ($Dispatch) { $Before } else { $Before * 25 }
$from = $at - $window; if ($from -lt 1) { $from = 1 }
$lines = Get-Content -LiteralPath $Log -TotalCount ($at + $After) | Select-Object -Skip ($from - 1)
$beforeLines = @($lines | Select-Object -First ($at - $from))
$afterLines = @($lines | Select-Object -Skip ($at - $from + 1))
if (-not $Dispatch) { $beforeLines = @($beforeLines | Where-Object { $_ -notlike '`[dispatch`]*' }) }

# Collapse runs of identical lines.
$out = @(); $prev = $null; $count = 0
foreach ($l in $beforeLines) {
    if ($l -eq $prev) { $count++; continue }
    if ($null -ne $prev) { $out += $(if ($count -gt 1) { "$prev   (x$count)" } else { $prev }) }
    $prev = $l; $count = 1
}
if ($null -ne $prev) { $out += $(if ($count -gt 1) { "$prev   (x$count)" } else { $prev }) }

$shownCount = if ($out.Count -lt $Before) { $out.Count } else { $Before }
Write-Host "`n## $shownCount lines before$(if (-not $Dispatch) { ' (no [dispatch] lines)' })"
$out | Select-Object -Last $Before | ForEach-Object { Write-Host "  $_" }
Write-Host "`n## after"
$afterLines | ForEach-Object { Write-Host "  $_" }
