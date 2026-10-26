<#
.SYNOPSIS
  Which of a game's PSP imports have a handler, and which are still missing.

.DESCRIPTION
  Reads the game's import lists (EBOOT + its own PRX modules) and the register_hle
  calls in its host\ folder. Imports from the game's own PRX modules (kjfs, zlibdec,
  sound3, ...) count as "game module": they're resolved to lifted code, not HLE.

  Prints totals and the missing imports grouped by library (boot-critical libraries
  first). Writes the full table to logs\<game>\hle-coverage.md.

.EXAMPLE
  .\psp.ps1 coverage -Game pw
  .\psp.ps1 coverage -Game bbs -All      # print every missing import, not just the top
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game,
    [switch] $All
)
. "$PSScriptRoot\common.ps1"
$g = Get-PspGame $Game
$names = Get-NidNames
$registered = Get-RegisteredHles @($g.Host)
$modulesDir = Join-Path $g.Data 'disc-files\PSP_GAME\USRDIR\modules'

# Network/online libraries matter last for booting to gameplay.
$late = @('sceNet', 'sceNetAdhoc', 'sceNetAdhocMatching', 'sceNetAdhocctl', 'sceNetInet', 'sceNetApctl',
          'sceNetResolver', 'sceHttp', 'sceSsl', 'sceNp', 'sceNpService', 'sceNpAuth', 'sceWlanDrv')

$rows = @()
$seen = @{}
foreach ($csv in $g.Imports) {
    if (-not (Test-Path -LiteralPath $csv)) { Write-Host "missing import list: $(Get-RelPath $csv)"; continue }
    $from = (Split-Path -Leaf $csv) -replace '-analysis_imports\.csv$', '' -replace '_imports\.csv$', ''
    foreach ($imp in Import-Csv -LiteralPath $csv) {
        $nid = Format-Nid $imp.nid
        $key = "$($imp.library)/$nid"
        if ($seen[$key]) { continue }
        $seen[$key] = $true
        $state = if ($registered[$nid]) { 'handled' }
                 elseif (Test-Path -LiteralPath (Join-Path $modulesDir "$($imp.library).prx")) { 'game module' }
                 else { 'MISSING' }
        $name = $names[$nid]
        if ($name) { $name = ($name -split '::')[1] } else { $name = '?' }
        $rows += @{ Library = $imp.library; Nid = "0x$nid"; Name = $name; State = $state; From = $from
                                   Late = ($late -contains $imp.library) }
    }
}

$handled = @($rows | Where-Object { $_.State -eq 'handled' }).Count
$module = @($rows | Where-Object { $_.State -eq 'game module' }).Count
$missing = @($rows | Where-Object { $_.State -eq 'MISSING' })
Write-Host "# $($g.Name): $($rows.Count) imports"
Write-Host "  handled $handled   game module $module   MISSING $($missing.Count) ($(@($missing | Where-Object { $_.Late }).Count) of them network/online)"

Write-Host "`n## Missing, boot-relevant first"
$groups = $missing | Sort-Object { $_.Late }, { $_.Library }, { $_.Name } | Group-Object { $_.Library }
$shown = 0
foreach ($grp in $groups) {
    $tag = if ($grp.Group[0].Late) { ' (network: later)' } else { '' }
    $list = ($grp.Group | ForEach-Object { if ($_.Name -ne '?') { $_.Name } else { $_.Nid } }) -join ', '
    if (-not $All -and $list.Length -gt 160) { $list = $list.Substring(0, 160) + ' ...' }
    Write-Host "  $($grp.Name) [$($grp.Count)]$tag  $list"
    $shown++
    if (-not $All -and $shown -ge 15) { Write-Host "  ... $($groups.Count - $shown) more libraries (use -All)"; break }
}

New-Item -ItemType Directory -Force -Path $g.Logs | Out-Null
$out = Join-Path $g.Logs 'hle-coverage.md'
$md = @("# HLE coverage: $($g.Name) ($(Get-Date -Format 'yyyy-MM-dd HH:mm'))", '',
        "handled $handled / game module $module / MISSING $($missing.Count) of $($rows.Count)", '',
        '| State | Library | NID | Name | Imported from |', '|---|---|---|---|---|')
$md += $rows | Sort-Object { $_.State }, { $_.Library }, { $_.Name } | ForEach-Object { "| $($_.State) | $($_.Library) | $($_.Nid) | $($_.Name) | $($_.From) |" }
Set-Content -LiteralPath $out -Value $md -Encoding UTF8
Write-Host "`nfull table: $(Get-RelPath $out)   details for one: .\psp.ps1 hle <NID>"
