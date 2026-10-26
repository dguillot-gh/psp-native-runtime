<#
.SYNOPSIS
  Everything about one PSP import (NID) in one short report.

.DESCRIPTION
  Use it when a run stops with "Missing HLE import <lib>::<NID>" or when you need to
  check a handler. It reports:
    - the function name (configs\nids.csv, else the PPSSPP-derived name table)
    - which game imports it, and from which module (EBOOT / kjfs / ...)
    - where each game's host already registers it (file:line)
    - whether the shared NID registry knows it
    - an existing implementation in the VCS reference profile to model yours on,
      with a code excerpt

.EXAMPLE
  .\psp.ps1 hle 0x71B19E77
  .\psp.ps1 hle sceIoLseekAsync          # look up by name instead
  .\psp.ps1 hle 0x71B19E77 -Lines 40     # longer code excerpt
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)][string] $Nid,
    [int] $Lines = 25
)
. "$PSScriptRoot\common.ps1"
$names = Get-NidNames

# Accept a function name as well as a NID.
if ($Nid -notmatch '^(0[xX])?[0-9A-Fa-f]{1,8}[uU]?$') {
    $hit = @($names.Keys | Where-Object { $names[$_] -like "*::$Nid" })
    if ($hit.Count -eq 0) { Write-Host "No NID found with the name '$Nid'."; exit 1 }
    $Nid = $hit[0]
}
$n = Format-Nid $Nid
$name = $names[$n]
if (-not $name) { $name = '(unknown name: not in nids.csv or the reference table)' }
Write-Host "# 0x$n  $name"

# Who imports it.
Write-Host "`n## Imported by"
$any = $false
foreach ($id in $PspGames.Keys) {
    $g = Get-PspGame $id
    foreach ($csv in $g.Imports) {
        if (-not (Test-Path -LiteralPath $csv)) { continue }
        Import-Csv -LiteralPath $csv | Where-Object { (Format-Nid $_.nid) -eq $n } | ForEach-Object {
            $module = (Split-Path -Leaf $csv) -replace '-analysis_imports\.csv$', '' -replace '_imports\.csv$', ''
            Write-Host "  $id  $($_.library)  stub $($_.stub_address)  (from $module)"
            $any = $true
        }
    }
}
if (-not $any) { Write-Host '  no game import list contains it' }

# Where it is registered.
Write-Host "`n## Registered in our hosts"
$any = $false
foreach ($id in $PspGames.Keys) {
    $g = Get-PspGame $id
    $reg = Get-RegisteredHles @($g.Host)
    foreach ($r in @($reg[$n])) {
        if ($r) { Write-Host "  $id  $(Get-RelPath $r.File):$($r.Line)"; $any = $true }
    }
}
if (-not $any) { Write-Host '  not registered in any game host' }

$registry = Join-Path $PspRuntime 'src\nid_registry.cpp'
$inRegistry = Select-String -LiteralPath $registry -Pattern "0x$n" -SimpleMatch -Quiet
$inCsv = Select-String -LiteralPath (Join-Path $PspRuntime 'configs\nids.csv') -Pattern "0x$n" -SimpleMatch -Quiet
Write-Host "`n## Shared NID tables"
Write-Host "  configs\nids.csv: $(if ($inCsv) { 'yes' } else { 'NO' })   src\nid_registry.cpp: $(if ($inRegistry) { 'yes' } else { 'NO' })"
# Registered handlers already work without these entries (sceIoLseekAsync does), so only
# suggest the lines for a NID that is not handled anywhere yet.
if (-not $any -and -not ($inCsv -and $inRegistry) -and $names[$n]) {
    $parts = $names[$n] -split '::'
    Write-Host "  to add:  $($parts[0]),0x$n,$($parts[1])          (nids.csv)"
    Write-Host "           add(`"$($parts[0])`", 0x$($n)u, `"$($parts[1])`");   (nid_registry.cpp)"
}

# Reference implementation in the VCS profile.
Write-Host "`n## Reference implementation (VCS profile)"
$vcs = Get-RegisteredHles @(Join-Path $PspRuntime 'profiles\vcs\host')
$ref = @($vcs[$n])[0]
if (-not $ref) { Write-Host '  none: the VCS profile does not implement it' }
else {
    Write-Host "  $(Get-RelPath $ref.File):$($ref.Line)"
    $start = $ref.Line - 1
    Get-Content -LiteralPath $ref.File -TotalCount ($start + $Lines) | Select-Object -Skip $start |
        ForEach-Object { Write-Host "    $_" }
}

Write-Host "`nReminder: args 1-4 in gpr[4..7], args 5-8 in gpr[8..11] (`$t0-`$t3), 9+ on the stack at gpr[29]; return via ctx.set_gpr(2u, v)."
