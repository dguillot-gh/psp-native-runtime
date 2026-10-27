<#
.SYNOPSIS
  Live view of a game's build / run / regen output, for a human to watch.

.DESCRIPTION
  Follows the newest log in logs\<game>\ and switches to the next one when stage.ps1
  starts a new stage. Leave it running in a terminal (VS Code's terminal panel, or a
  separate window) while the agent works: the agent's own console only gets the short
  summary, and you see the full compiler / trace output here.

  stage.ps1 ends each log with a "# stage done" line; that's how this knows a log is
  finished. Ctrl+C to stop.

.EXAMPLE
  .\psp.ps1 watch -Game pw
  .\psp.ps1 watch -Game pw -Tail 100     # show more of the current log first
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game,
    [int] $Tail = 40,
    # Run even inside a Claude Code shell (it never returns, so normally refused there).
    [switch] $Force
)
. "$PSScriptRoot\common.ps1"
# It never exits on its own. Run by the agent itself, it would hang the agent's session.
if ($env:CLAUDECODE -and -not $Force) {
    Write-Host 'watch is for the human: it never exits. Agent: do not run it. Ask the user to start'
    Write-Host "the VS Code task 'PSP: watch $Game' or to run .\psp.ps1 watch -Game $Game in their own terminal."
    exit 0
}
$g = Get-PspGame $Game
New-Item -ItemType Directory -Force -Path $g.Logs | Out-Null
$doneMarker = '# stage done'

function Get-NewestLog {
    Get-ChildItem -LiteralPath $g.Logs -Filter '*.log' -File | Sort-Object LastWriteTime -Descending | Select-Object -First 1
}

# Finished = ends with the marker, or untouched for 10 minutes (logs from before the
# marker existed, or a stage that was killed). A live build can be silent for a while
# compiling one unit, so the age limit is generous.
function Test-LogDone([string] $Path) {
    if ((Get-Content -LiteralPath $Path -Tail 3) -contains $doneMarker) { return $true }
    return (Get-Item -LiteralPath $Path).LastWriteTime -lt (Get-Date).AddMinutes(-10)
}

Write-Host "Watching $(Get-RelPath $g.Logs) for $($g.Name). Ctrl+C to stop." -ForegroundColor Cyan
$current = $null
$shown = @{}
while ($true) {
    $newest = Get-NewestLog
    if (-not $newest -or $shown[$newest.FullName]) { Start-Sleep -Seconds 1; continue }
    $current = $newest.FullName
    $shown[$current] = $true
    Write-Host ''
    Write-Host "===== $($newest.Name)  ($(Get-Date -Format 'HH:mm:ss')) =====" -ForegroundColor Cyan
    if (Test-LogDone $current) {
        # Already finished (e.g. watcher started late): show its end, wait for the next one.
        Get-Content -LiteralPath $current -Tail $Tail
        Write-Host '----- (finished) waiting for the next stage -----' -ForegroundColor DarkGray
        continue
    }
    try {
        Get-Content -LiteralPath $current -Tail $Tail -Wait | ForEach-Object {
            if ($_ -eq $doneMarker) { throw 'PSP_STAGE_DONE' }
            $color = if ($_ -match ': (fatal )?error |Missing HLE import|bring-up failed|Runtime stopped') { 'Red' }
                     elseif ($_ -match ' warning ') { 'Yellow' }
                     elseif ($_ -like '# *') { 'DarkGray' }
                     else { 'Gray' }
            Write-Host $_ -ForegroundColor $color
        }
    } catch {
        if ("$_" -notlike '*PSP_STAGE_DONE*') { throw }
    }
    Write-Host '----- stage done; waiting for the next one -----' -ForegroundColor DarkGray
}
