[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string] $GameId,
    [ValidateSet('all','analyze','recompile','build','run')][string] $Stage = 'all',
    [int] $MaxDispatch = 300000,
    [switch] $DryRun
)
. (Join-Path $PSScriptRoot 'psp-common.ps1')
$entry = Get-PspGameConfig $GameId
$cfg = $entry.Config
Start-PspLog $GameId -DryRun:$DryRun
try {
    foreach ($path in @($cfg.ebootPath, $cfg.discRoot)) { if (-not (Test-Path -LiteralPath $path)) { throw "Configured input is missing: $path" } }
    if ($cfg.patchSource -and (Test-Path -LiteralPath $cfg.patchSource -PathType Leaf)) {
        $currentHash = (Get-FileHash -LiteralPath $cfg.patchSource -Algorithm SHA256).Hash.ToLower()
        if ($currentHash -ne $cfg.patchSha256) { Write-PspLine $GameId 'NOTICE: RemasteredControls source changed since registration; update config to refresh recorded hash.' }
    }
    $analysisDir = Join-Path $entry.Dir 'analysis'
    $generatedDir = Join-Path $entry.Dir 'generated'
    $buildDir = Join-Path $entry.Dir 'build'
    $analyze = Get-PspTool 'psp_analyze'
    $recomp = Get-PspTool 'psp_recomp'
    if ($Stage -in @('all','analyze')) {
        Ensure-PspFrameworkTools $GameId -DryRun:$DryRun
        $reportPath = Join-Path $analysisDir 'report.json'
        $code = Invoke-PspNative $GameId $analyze @($cfg.ebootPath, $reportPath) -DryRun:$DryRun
        if ($code -ne 0) { throw "Analysis failed ($code)" }
        if ($Stage -eq 'analyze') { return }
    }
    if ($Stage -in @('all','recompile')) {
        Ensure-PspFrameworkTools $GameId -DryRun:$DryRun
        $code = Invoke-PspNative $GameId $recomp @($cfg.ebootPath, '--auto', $generatedDir, $cfg.loadBase, $cfg.unitSpan) -DryRun:$DryRun
        if ($code -ne 0) { throw "Recompilation failed ($code)" }
        if ($Stage -eq 'recompile') { return }
    }
    if ($Stage -in @('all','build')) {
        $cmake = (Get-Command cmake -ErrorAction Stop).Source
        $configure = @('-S', $script:PspRepo, '-B', $buildDir, '-DPSPRECOMP_PROFILE=bringup', "-DPSP_BRINGUP_GENERATED_DIR=$generatedDir", '-DPSPRECOMP_BUILD_TESTS=OFF')
        $code = Invoke-PspNative $GameId $cmake $configure -DryRun:$DryRun
        if ($code -ne 0) { throw "Game host configure failed ($code)" }
        $code = Invoke-PspNative $GameId $cmake @('--build', $buildDir, '--config', 'Release', '--target', 'PSPBringup', '--parallel', '2') -DryRun:$DryRun
        if ($code -ne 0) { throw "Game host build failed ($code)" }
        if ($Stage -eq 'build') { return }
    }
    if ($Stage -in @('all','run')) {
        $hostExe = Join-Path $buildDir 'profiles\bringup\Release\PSPBringup.exe'
        if (-not $DryRun -and -not (Test-Path -LiteralPath $hostExe -PathType Leaf)) { throw "Bring-up executable not found: $hostExe" }
        $code = Invoke-PspNative $GameId $hostExe @($cfg.ebootPath, $cfg.discRoot, "$MaxDispatch") -DryRun:$DryRun
        if ($code -eq 3) { Write-PspLine $GameId 'DIAGNOSTIC STOP: reached an unsupported PSP import; see the first missing-import line above.' }
        elseif ($code -ne 0) { throw "Bring-up host exited with code $code" }
        else { Write-PspLine $GameId 'Bring-up harness completed its dispatch budget; this does not imply the game is playable.' }
    }
} catch {
    Write-PspLine $GameId "FAIL: $($_.Exception.Message)"
    exit 1
}
