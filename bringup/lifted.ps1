<#
.SYNOPSIS
  Is a guest address lifted? One short report for an "invalid internal function entry" stop.

.DESCRIPTION
  Searches every generated corpus of the game (generated-v2 or the old corpus, kjfs-generated, ...)
  and reports:
    - whether the address has a label (L_XXXXXXXX), with file:line
    - if not, the nearest labels around it in the unit that should hold it
    - every place the corpus mentions the address (jal targets, materialized pointers)
  An address with no label and no mention in the corpus was never seeded: it's reached only through
  a pointer stored in data (vtable, .cplinit static-initializer table, callback). That's a codegen
  seed gap in psp-native-runtime\src\program_analysis.cpp, not an HLE problem.

.EXAMPLE
  .\psp.ps1 lifted 0x0880A5DC -Game bbs
  .\psp.ps1 lifted 09E0195C -Game pw
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)][string] $Address,
    [Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game,
    [int] $Max = 8
)
. "$PSScriptRoot\common.ps1"
$g = Get-PspGame $Game

$hex = ($Address -replace '^0[xX]', '' -replace '[uU]$', '').ToUpper()
if ($hex -notmatch '^[0-9A-F]{1,8}$') { Write-Host "Not an address: $Address"; exit 1 }
$hex = $hex.PadLeft(8, '0')
$addr = [int64]"0x$hex"
Write-Host "# 0x$hex ($($g.Name))"

$corpora = @(Get-ChildItem -LiteralPath $g.Data -Directory | Where-Object {
    Test-Path -LiteralPath (Join-Path $_.FullName 'generated_unit_0000.cpp') })
# The build prefers generated-v2 over the old corpus once it exists (stage.ps1); so do we.
if (@($corpora | Where-Object { $_.Name -eq 'generated-v2' }).Count -gt 0) {
    $corpora = @($corpora | Where-Object { $_.Name -ne 'generated-psprecomp-fixed32k' })
}
if ($corpora.Count -eq 0) { Write-Host "No generated corpus under $($g.Data)."; exit 1 }

$found = $false
foreach ($c in $corpora) {
    $hits = @(Select-String -Path (Join-Path $c.FullName 'generated_unit_*.cpp') -Pattern "^L_${hex}:" -List)
    foreach ($h in $hits) { Write-Host "lifted: yes  $(Get-RelPath $h.Path):$($h.LineNumber)"; $found = $true }
}

if (-not $found) {
    Write-Host 'lifted: NO label anywhere'
    # Nearest labels in the unit that covers it (all corpora use base 0x08804000, span 0x8000;
    # PRX corpora such as kjfs-generated start at their own base, so check each file's labels).
    foreach ($c in $corpora) {
        $before = $null; $after = $null; $file = $null
        foreach ($f in @(Get-ChildItem -LiteralPath $c.FullName -Filter 'generated_unit_*.cpp')) {
            foreach ($m in @(Select-String -LiteralPath $f.FullName -Pattern "^L_$($hex.Substring(0,5))[0-9A-F]{3}:")) {
                $v = [int64]"0x$($m.Line.Substring(2, 8))"
                if ($v -lt $addr -and ($null -eq $before -or $v -gt $before.V)) { $before = @{ V = $v; L = $m }; $file = $f }
                if ($v -gt $addr -and ($null -eq $after -or $v -lt $after.V)) { $after = @{ V = $v; L = $m } }
            }
        }
        if ($before) { Write-Host ("  nearest before: L_{0:X8}  {1}:{2}" -f $before.V, (Get-RelPath $before.L.Path), $before.L.LineNumber) }
        if ($after) { Write-Host ("  nearest after:  L_{0:X8}  {1}:{2}" -f $after.V, (Get-RelPath $after.L.Path), $after.L.LineNumber) }
    }
}

Write-Host "`n## Mentions of 0x$hex in the corpus (first $Max)"
$refs = @(foreach ($c in $corpora) {
    Select-String -Path (Join-Path $c.FullName 'generated_unit_*.cpp') -Pattern "0x${hex}u?\b" |
        Where-Object { $_.Line -notmatch "^L_${hex}:" } | Select-Object -First $Max
})
foreach ($r in ($refs | Select-Object -First $Max)) { Write-Host "  $(Get-RelPath $r.Path):$($r.LineNumber)  $($r.Line.Trim())" }
if ($refs.Count -eq 0) { Write-Host '  none' }

Write-Host "`n## Reading"
if ($found) {
    Write-Host '- It is lifted. If the run still rejects it, it is not a registered *entry*: check'
    Write-Host '  generated_registry.cpp for the address and the codegen entry filter.'
} elseif ($refs.Count -eq 0) {
    Write-Host '- Never seeded: nothing in the code points at it, so it is reached through a pointer in'
    Write-Host '  data (vtable, .cplinit, callback table). Fix the seed scan in'
    Write-Host '  psp-native-runtime\src\program_analysis.cpp (collect_initial_seeds), then rebuild'
    Write-Host '  psp_recomp, regen and build. Ask one sub-agent to find which ELF section holds the'
    Write-Host '  pointer if that is not obvious.'
} else {
    Write-Host '- Referenced but not lifted: the seed was rejected or its function analysis stopped'
    Write-Host '  early. Look at the referencing lines above, then program_analysis.cpp.'
}
