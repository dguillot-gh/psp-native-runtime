[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string] $GameId,
    [Parameter(Mandatory = $true)][string] $Name,
    [Parameter(Mandatory = $true)][string] $EbootPath,
    [Parameter(Mandatory = $true)][string] $DiscRoot,
    [string] $PatchSource,
    [string] $LoadBase = '0x08804000',
    [string] $UnitSpan = '0x8000',
    [switch] $Update,
    [switch] $DryRun
)
. (Join-Path $PSScriptRoot 'psp-common.ps1')
Start-PspLog $GameId -DryRun:$DryRun
try {
    if (-not (Test-Path -LiteralPath $EbootPath -PathType Leaf)) { throw "Decrypted ELF/EBOOT not found: $EbootPath" }
    if (-not (Test-Path -LiteralPath $DiscRoot -PathType Container)) { throw "Extracted disc root not found: $DiscRoot" }
    if (-not $PatchSource) {
        if ($GameId -match 'bbs|birth.?by.?sleep') { $PatchSource = Join-Path $script:PspWorkspace 'RemasteredControls\KingdomHearts\main.c' }
        elseif ($GameId -match 'peace.?walker|mgspw') { $PatchSource = Join-Path $script:PspWorkspace 'RemasteredControls\MetalGearSolid\main.c' }
    }
    $patchHash = $null
    if ($PatchSource -and (Test-Path -LiteralPath $PatchSource -PathType Leaf)) {
        $PatchSource = (Resolve-Path -LiteralPath $PatchSource).Path
        $patchHash = (Get-FileHash -LiteralPath $PatchSource -Algorithm SHA256).Hash.ToLower()
    } elseif ($PatchSource) { throw "Patch source not found: $PatchSource" }

    $gameDir = Join-Path (Join-Path $script:PspWorkspace 'games') $GameId
    $configPath = Join-Path $gameDir 'game.json'
    if ((Test-Path -LiteralPath $configPath) -and -not $Update) { throw "Config exists: $configPath (use -Update to change it)" }
    Write-PspLine $GameId "registering '$Name'"
    Write-PspLine $GameId "EBOOT: $((Resolve-Path -LiteralPath $EbootPath).Path)"
    Write-PspLine $GameId "disc:  $((Resolve-Path -LiteralPath $DiscRoot).Path)"
    if ($patchHash) {
        Write-PspLine $GameId "RemasteredControls reference: $PatchSource (SHA-256 $patchHash)"
        Write-PspLine $GameId 'native controller port: pending; the PSP PRX source is recorded as reference, not injected into a native executable'
    } else { Write-PspLine $GameId 'RemasteredControls reference: none' }
    if ($DryRun) { Write-PspLine $GameId "would create workspace: $gameDir"; exit 0 }

    foreach ($subdir in @('analysis', 'generated', 'build')) {
        New-Item -ItemType Directory -Force -Path (Join-Path $gameDir $subdir) | Out-Null
    }
    $config = [ordered]@{
        schemaVersion = 1; id = $GameId; name = $Name
        ebootPath = (Resolve-Path -LiteralPath $EbootPath).Path
        discRoot = (Resolve-Path -LiteralPath $DiscRoot).Path
        loadBase = $LoadBase; unitSpan = $UnitSpan
        patchSource = $PatchSource; patchSha256 = $patchHash
        nativeControlPatchStatus = $(if ($patchHash) { 'reference-only' } else { 'none' })
    }
    $config | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $configPath -Encoding UTF8
    Write-PspLine $GameId "created $configPath"
    Write-PspLine $GameId 'workspace ready; next run scripts\RUN-ALL.ps1'
} catch {
    Write-PspLine $GameId "FAIL: $($_.Exception.Message)"
    exit 1
}
