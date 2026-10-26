# Shared helpers for the bringup\ tools. Dot-source it: . "$PSScriptRoot\common.ps1"
# Plain cmdlets, hashtables and arrays only: the work PC runs PowerShell in
# Constrained Language Mode, which blocks .NET types and static method calls.
$ErrorActionPreference = 'Stop'
# Workspace root = the folder that holds psp-native-runtime, the game repos and extracted\
$PspRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$PspRuntime = Join-Path $PspRoot 'psp-native-runtime'

# Keep in step with the $games table in ..\psp.ps1.
$PspGames = @{
    pw  = @{ Name = 'Metal Gear Solid: Peace Walker'; Dir = 'mgs-peace-walker'; Data = 'extracted\MetalGearSolidPeaceWalker'
             Imports = @('main-analysis_imports.csv', 'kjfs-analysis_imports.csv') }
    bbs = @{ Name = 'Kingdom Hearts: Birth by Sleep'; Dir = 'kh-bbs'; Data = 'extracted\KingdomHeartsBirthBySleep'
             Imports = @('analysis\ppsspp_dump_report_imports.csv') }
}

function Get-PspGame([string] $Game) {
    $g = $PspGames[$Game]
    if (-not $g) { throw "Unknown game '$Game' (known: $($PspGames.Keys -join ', '))" }
    return @{
        Id = $Game; Name = $g.Name
        Dir = Join-Path $PspRoot $g.Dir
        Host = Join-Path (Join-Path $PspRoot $g.Dir) 'host'
        Data = Join-Path $PspRoot $g.Data
        Logs = Join-Path $PspRoot "logs\$Game"
        Imports = @($g.Imports | ForEach-Object { Join-Path (Join-Path $PspRoot $g.Data) $_ })
    }
}

# "0x71b19e77" / "71B19E77" / "0x71B19E77u" -> "71B19E77"
function Format-Nid([string] $Nid) {
    $n = ($Nid -replace '^0[xX]', '' -replace '[uU]$', '').ToUpper()
    if ($n -notmatch '^[0-9A-F]{1,8}$') { throw "Not a NID: $Nid" }
    return $n.PadLeft(8, '0')
}

# NID -> name. Sources: our configs\nids.csv, then the PPSSPP-derived name table in
# references\gow-psp-recomp (read at run time only, never copied into our repos).
$script:NidNames = $null
function Get-NidNames {
    if ($script:NidNames) { return $script:NidNames }
    $names = @{}
    $ref = Join-Path $PspRoot 'references\gow-psp-recomp\re\out\psp_nids_ppsspp.json'
    if (Test-Path -LiteralPath $ref) {
        $json = Get-Content -LiteralPath $ref -Raw | ConvertFrom-Json
        foreach ($p in $json.PSObject.Properties) {
            $e = @($p.Value)[0]
            $names[$p.Name.ToUpper().PadLeft(8, '0')] = "$($e.table)::$($e.name)"
        }
    }
    $csv = Join-Path $PspRuntime 'configs\nids.csv'
    if (Test-Path -LiteralPath $csv) {
        Get-Content -LiteralPath $csv | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object {
            $f = $_ -split ','
            if ($f.Count -ge 3 -and $f[2]) { $names[(Format-Nid $f[1])] = "$($f[0])::$($f[2])" }
        }
    }
    $script:NidNames = $names
    return $names
}

# All register_hle("<lib>", 0x<NID>u, ...) calls in the given folders.
# Returns @{ NID = @(@{Lib; File; Line}) }
function Get-RegisteredHles([string[]] $Folders) {
    $found = @{}
    foreach ($folder in $Folders) {
        if (-not (Test-Path -LiteralPath $folder)) { continue }
        Get-ChildItem -LiteralPath $folder -Filter *.cpp -File | ForEach-Object {
            Select-String -LiteralPath $_.FullName -Pattern 'register_hle\(\s*"([A-Za-z0-9_]+)"\s*,\s*0x([0-9A-Fa-f]{1,8})u?' -AllMatches |
                ForEach-Object {
                    foreach ($m in $_.Matches) {
                        $nid = $m.Groups[2].Value.ToUpper().PadLeft(8, '0')
                        if (-not $found[$nid]) { $found[$nid] = @() }
                        $found[$nid] += @{ Lib = $m.Groups[1].Value; File = $_.Path; Line = $_.LineNumber }
                    }
                }
        }
    }
    return $found
}

# Path relative to the workspace root, for short output.
function Get-RelPath([string] $Path) {
    if ($Path -like "$PspRoot*") { return $Path.Substring($PspRoot.Length).TrimStart('\') }
    return $Path
}

# Newest run log for a game: logs\<game>\*-run.log from psp.ps1, else none.
function Get-LatestRunLog($G) {
    if (-not (Test-Path -LiteralPath $G.Logs)) { return $null }
    return Get-ChildItem -LiteralPath $G.Logs -Filter '*-run.log' -File | Sort-Object LastWriteTime -Descending | Select-Object -First 1
}
