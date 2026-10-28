<#
.SYNOPSIS
  Build and run the host-side scheduler/frame-dump test for one game (no game code, ~1 minute).

.DESCRIPTION
  Builds the SchedulerTest target from the game's CMake (bringup\tests\scheduler_test.cpp
  + the game's host\thread_manager.cpp + VCS framebuffer_capture.cpp) in the game's
  existing out\ folder, then runs it. Each scenario prints PASS/FAIL; exit 0 = all passed.
  Run it after any change to host\thread_manager.cpp, before the full build and game run:
  a FAIL here costs a minute instead of a full run.
  Needs one normal `.\psp.ps1 -Game <game> -Stage build` first (it configures out\).

.EXAMPLE
  .\psp.ps1 test -Game pw
#>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game)
. "$PSScriptRoot\common.ps1"
$g = Get-PspGame $Game
$buildDir = Join-Path $g.Dir 'out'
if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'CMakeCache.txt'))) {
    Write-Host "No configured build in $(Get-RelPath $buildDir). Run first: .\psp.ps1 -Game $Game -Stage build"
    exit 1
}
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    # CMake ships inside Visual Studio even when it is not on PATH (same lookup as stage.ps1).
    $vs = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $vs) { Write-Host 'cmake not found on PATH or in Visual Studio'; exit 1 }
    $cmake = $vs.FullName
}
if (-not (Test-Path -LiteralPath $g.Logs)) { New-Item -ItemType Directory -Path $g.Logs | Out-Null }
$log = Join-Path $g.Logs "$(Get-Date -Format 'yyyyMMdd-HHmmss')-test.log"
Write-Host "# $($g.Name): scheduler test"
# Re-run the configure step so a CMakeLists.txt change (the SchedulerTest target) is picked up.
& $cmake $buildDir *> $log
& $cmake --build $buildDir --config Release --target SchedulerTest *>> $log
if ($LASTEXITCODE -ne 0) {
    Write-Host '  build FAILED. First errors:'
    Select-String -LiteralPath $log -Pattern ': (fatal )?error [A-Z]+\d+' | Select-Object -First 8 |
        ForEach-Object { Write-Host "    $($_.Line.Trim())" }
    Write-Host "  full log: $(Get-RelPath $log)"
    exit 1
}
$exe = Join-Path $buildDir 'Release\SchedulerTest.exe'
$out = & $exe 2>&1
$code = $LASTEXITCODE
$out | Where-Object { "$_" -notmatch '^\[pw-thread\]' } | ForEach-Object { Write-Host "  $_" }
$out | Add-Content -LiteralPath $log
Write-Host "  exit $code ($(if ($code -eq 0) { 'all passed' } else { 'FAILURES: fix host\thread_manager.cpp before a game run' })); log: $(Get-RelPath $log)"
exit $code
