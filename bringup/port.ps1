<#
.SYNOPSIS
  Checklist of a game's missing imports that the VCS host already implements: copy, don't write.

.DESCRIPTION
  Joins logs\<game>\hle-coverage.md (run "coverage" first) with the register_hle calls in
  psp-native-runtime\profiles\vcs\host\vcs_profile.cpp. For each missing, non-network import
  that VCS has, it lists:
    - the vcs_profile.cpp line of the registration, and the handler's length in lines
    - "adapt" when the handler uses VCS's own thread system (thread_table, activate_next_thread,
      enqueue_continuation, GuestCallbackInvocation...). Those block, wake or run guest
      callbacks and need our ThreadManager calls instead. The rest copy as they are.
  Writes logs\<game>\vcs-port.md and prints a per-library summary.

.EXAMPLE
  .\psp.ps1 port -Game pw
  .\psp.ps1 port -Game bbs -Library sceDisplay     # only one library
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game,
    [string] $Library = ''
)
. "$PSScriptRoot\common.ps1"
$g = Get-PspGame $Game
$coverage = Join-Path $g.Logs 'hle-coverage.md'
if (-not (Test-Path -LiteralPath $coverage)) {
    Write-Host "No $(Get-RelPath $coverage). Run: .\psp.ps1 coverage -Game $Game"
    exit 1
}
$vcsFile = Join-Path $PspRoot 'psp-native-runtime\profiles\vcs\host\vcs_profile.cpp'
$lines = @(Get-Content -LiteralPath $vcsFile)

# Every registration line: NID -> line number (1-based).
$starts = @()
for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match 'register_hle\(\s*"([A-Za-z0-9_]+)"\s*,\s*0x([0-9A-Fa-f]{1,8})u?') {
        $starts += , @($i, (Format-Nid $Matches[2]), $Matches[1])
    }
}
$adaptPattern = 'thread_table|activate_next_thread|enqueue_continuation|GuestCallbackInvocation|ge_async|suspend_current|block_current'
$vcs = @{}
for ($k = 0; $k -lt $starts.Count; $k++) {
    $first = $starts[$k][0]
    # The handler runs until the next registration, capped so a long gap doesn't count.
    $last = if ($k + 1 -lt $starts.Count) { $starts[$k + 1][0] - 1 } else { $lines.Count - 1 }
    if ($last - $first -gt 400) { $last = $first + 400 }
    $body = ($lines[$first..$last] -join "`n")
    # A registration that only names a lambda defined earlier (e.g. wait_vblank) has its code
    # elsewhere: say so instead of guessing.
    $shared = $lines[$first] -match ',\s*[A-Za-z_][A-Za-z0-9_]*\s*\)\s*;\s*$'
    $vcs[$starts[$k][1]] = @{
        Line = $first + 1
        Length = $last - $first + 1
        Adapt = ($body -match $adaptPattern)
        Shared = $shared
    }
}

$net = 'Net|Http|Ssl|Np|Wlan'
$rows = @()
foreach ($line in Get-Content -LiteralPath $coverage) {
    $cols = @($line -split '\|' | ForEach-Object { $_.Trim() })
    if ($cols.Count -lt 5 -or $cols[1] -ne 'MISSING') { continue }
    $lib = $cols[2]; $nid = Format-Nid $cols[3]; $name = $cols[4]
    if ($lib -match $net) { continue }
    if ($Library -and $lib -ne $Library) { continue }
    $rows += , @($lib, $nid, $name, $vcs[$nid])
}

$out = @("# $($g.Name): missing imports VCS already implements", '',
         "From $(Get-RelPath $coverage) and psp-native-runtime\profiles\vcs\host\vcs_profile.cpp.",
         'Copy the handler at that line. "adapt" = it uses VCS''s thread system: swap in our',
         'ThreadManager calls (see CLAUDE.md "Adding an HLE"). "shared" = the registration names a',
         'lambda defined earlier in the file; find its definition.', '',
         '| Library | NID | Name | VCS line | Lines | Note |', '|---|---|---|---|---|---|')
$have = 0; $adapt = 0; $byLib = @{}
foreach ($r in ($rows | Sort-Object { $_[0] }, { $_[2] })) {
    $lib = $r[0]
    if (-not $byLib[$lib]) { $byLib[$lib] = @(0, 0) }
    $byLib[$lib][1]++
    if ($null -eq $r[3]) { continue }
    $have++; $byLib[$lib][0]++
    $note = @()
    if ($r[3].Adapt) { $note += 'adapt'; $adapt++ }
    if ($r[3].Shared) { $note += 'shared' }
    $out += "| $lib | 0x$($r[1]) | $($r[2]) | $($r[3].Line) | $($r[3].Length) | $($note -join ', ') |"
}
$out += ''
$out += "Not in VCS (write these, smallest first): " +
    (($rows | Where-Object { $null -eq $_[3] } | ForEach-Object { "$($_[0])::$($_[2])" }) -join ', ')
$report = Join-Path $g.Logs 'vcs-port.md'
Set-Content -LiteralPath $report -Value $out -Encoding UTF8

Write-Host "# $($g.Name): $have of $($rows.Count) missing non-network imports are in VCS ($adapt need thread adaptation)"
foreach ($lib in ($byLib.Keys | Sort-Object { - $byLib[$_][1] })) {
    Write-Host ("  {0,-22} {1,3} of {2,3} in VCS" -f $lib, $byLib[$lib][0], $byLib[$lib][1])
}
Write-Host "full checklist: $(Get-RelPath $report)"
