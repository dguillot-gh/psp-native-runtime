# Shared helpers for the per-game PSP pipeline. Game dumps and generated C++ stay
# in D:\psp-recomp\games\<id>, outside the source repository.
$ErrorActionPreference = 'Stop'
$script:PspRepo = Split-Path -Parent $PSScriptRoot
$script:PspWorkspace = Split-Path -Parent $script:PspRepo
$script:PspLogsRoot = Join-Path $script:PspWorkspace 'logs'
$script:PspRunLog = $null
$script:PspLatestLog = $null
$script:PspProgressLog = Join-Path $script:PspLogsRoot 'progress.log'

function Start-PspLog([string] $GameId, [switch] $DryRun) {
    New-Item -ItemType Directory -Force -Path $script:PspLogsRoot | Out-Null
    $dir = Join-Path $script:PspLogsRoot $GameId
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $script:PspRunLog = Join-Path $dir "$stamp.log"
    $script:PspLatestLog = Join-Path $dir 'latest.log'
    Set-Content -Path $script:PspRunLog -Value "PSP pipeline: $GameId  started $(Get-Date -Format o)" -Encoding UTF8
    Set-Content -Path $script:PspLatestLog -Value "PSP pipeline: $GameId  started $(Get-Date -Format o)" -Encoding UTF8
    if ($DryRun) { Write-PspLine $GameId 'DRY RUN: no native commands will be executed' }
}

function Write-PspLine([string] $GameId, [string] $Text) {
    $line = "$(Get-Date -Format 'HH:mm:ss') [$GameId] $Text"
    Write-Host $line -ForegroundColor Cyan
    if ($script:PspRunLog) { Add-Content -Path $script:PspRunLog -Value $line -Encoding UTF8 }
    if ($script:PspLatestLog) { Add-Content -Path $script:PspLatestLog -Value $line -Encoding UTF8 }
    Add-Content -Path $script:PspProgressLog -Value $line -Encoding UTF8
}

function Write-PspOutput([string] $GameId, [object] $Value) {
    $line = "$(Get-Date -Format 'HH:mm:ss') $Value"
    Write-Host $line
    if ($script:PspRunLog) { Add-Content -Path $script:PspRunLog -Value $line -Encoding UTF8 }
    if ($script:PspLatestLog) { Add-Content -Path $script:PspLatestLog -Value $line -Encoding UTF8 }
}

function Invoke-PspNative([string] $GameId, [string] $File, [string[]] $Arguments, [switch] $DryRun) {
    if ($DryRun) {
        Write-PspLine $GameId "would run: $File $($Arguments -join ' ')"
        return 0
    }
    if (-not (Test-Path -LiteralPath $File -PathType Leaf)) { throw "Command not found: $File" }
    Write-PspLine $GameId "run: $File $($Arguments -join ' ')"
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $File @Arguments 2>&1 | ForEach-Object { Write-PspOutput $GameId $_ }
    $code = $LASTEXITCODE
    $ErrorActionPreference = $old
    Write-PspLine $GameId "exit code: $code"
    return [int]$code
}

function Get-PspGameConfig([string] $GameId) {
    if ($GameId -notmatch '^[a-zA-Z0-9][a-zA-Z0-9_-]*$') { throw "Invalid game id: $GameId" }
    $dir = Join-Path (Join-Path $script:PspWorkspace 'games') $GameId
    $path = Join-Path $dir 'game.json'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "No game config at $path. Run scripts\NEW-GAME.ps1 first." }
    $cfg = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    return [pscustomobject]@{ Id = $GameId; Dir = $dir; ConfigPath = $path; Config = $cfg }
}

function Get-PspTool([string] $Name) {
    $candidate = Join-Path $script:PspRepo "out\framework\Release\$Name.exe"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    $candidate = Join-Path $script:PspRepo "out\framework\$Name.exe"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    return $null
}

function Ensure-PspFrameworkTools([string] $GameId, [switch] $DryRun) {
    $analyze = Get-PspTool 'psp_analyze'
    $recomp = Get-PspTool 'psp_recomp'
    if ($analyze -and $recomp) { return }
    $cmake = Get-Command cmake -ErrorAction SilentlyContinue
    if (-not $cmake) { throw 'CMake is missing from PATH; install Visual Studio 2022 C++ Build Tools and CMake.' }
    $buildDir = Join-Path $script:PspRepo 'out\framework'
    $configure = @('-S', $script:PspRepo, '-B', $buildDir, '-DPSPRECOMP_PROFILE=', '-DPSPRECOMP_BUILD_TESTS=OFF')
    $code = Invoke-PspNative $GameId $cmake.Source $configure -DryRun:$DryRun
    if ($code -ne 0) { throw "Framework configure failed ($code)" }
    $build = @('--build', $buildDir, '--config', 'Release', '--target', 'psp_analyze', 'psp_recomp', '--parallel', '2')
    $code = Invoke-PspNative $GameId $cmake.Source $build -DryRun:$DryRun
    if ($code -ne 0) { throw "Framework tools build failed ($code)" }
}
