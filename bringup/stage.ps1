<#
.SYNOPSIS
  One entry point for the PSP bring-up loop: regen -> build -> run -> summary.

.DESCRIPTION
  Works from whatever drive letter the USB drive has (paths come from this
  script's own folder). The full compiler / trace output goes to a log file;
  the console only gets a short summary, so a coding agent's context is not
  flooded with 40 MB traces.

  After every stage it writes   logs\<game>\summary.md   (read this first)
  and appends one line to       logs\<game>\history.tsv  (progress over time).

.EXAMPLE
  .\psp.ps1 -Game pw  -Stage build
  .\psp.ps1 -Game pw  -Stage run -Trace
  .\psp.ps1 -Game bbs -Stage regen      # BBS corpus predates the codegen fix
  .\psp.ps1 -Game bbs -Stage all
  .\psp.ps1 -Game pw  -Stage run -DryRun
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('pw', 'bbs')][string] $Game,
    [ValidateSet('regen', 'build', 'run', 'all')][string] $Stage = 'all',
    [uint64] $MaxDispatch = 300000,
    # Sets PSPRECOMP_TRACE / THREAD_DIAG (+ KJFS_TRACE for pw). Logs get big.
    [switch] $Trace,
    # Extra PSPRECOMP_* switches, e.g. -Env @{ PSPRECOMP_IO_TRACE = '1' }
    [hashtable] $Env = @{},
    [switch] $DryRun
)
$ErrorActionPreference = 'Stop'
# Workspace root = the folder that holds psp-native-runtime, the game repos and extracted\
$Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$Runtime = Join-Path $Root 'psp-native-runtime'
$Recomp = Join-Path $Runtime 'out\framework\Release\psp_recomp.exe'

# --- Per-game layout --------------------------------------------------------
$games = @{
    pw  = @{
        Name = 'Metal Gear Solid: Peace Walker'; Dir = 'mgs-peace-walker'
        Target = 'PeaceWalkerBringup'; Data = 'extracted\MetalGearSolidPeaceWalker'
        CorpusVar = 'PW_GENERATED_DIR'
        # Extra module corpora. kjfs-generated holds HAND-ADDED [kjfs-...] trace
        # hooks: never regenerate it with this script.
        Extra = [ordered]@{ PW_KJFS_GENERATED_DIR = 'kjfs-generated'; PW_ZLIBDEC_GENERATED_DIR = 'zlibdec-generated' }
    }
    bbs = @{
        Name = 'Kingdom Hearts: Birth by Sleep'; Dir = 'kh-bbs'
        Target = 'BBSBringup'; Data = 'extracted\KingdomHeartsBirthBySleep'
        CorpusVar = 'BBS_GENERATED_DIR'; Extra = [ordered]@{}
    }
}
$g = $games[$Game]
$GameDir = Join-Path $Root $g.Dir
$BuildDir = Join-Path $GameDir 'out'
$DataDir = Join-Path $Root $g.Data
$Eboot = Join-Path $DataDir 'decrypted\EBOOT.BIN.dec'
$Disc = Join-Path $DataDir 'disc-files'
# regen writes generated-v2; the build prefers it once it exists.
$CorpusOld = Join-Path $DataDir 'generated-psprecomp-fixed32k'
$CorpusNew = Join-Path $DataDir 'generated-v2'
$Corpus = if (Test-Path -LiteralPath (Join-Path $CorpusNew 'generated_registry.cpp')) { $CorpusNew } else { $CorpusOld }

# --- Logging ----------------------------------------------------------------
$LogDir = Join-Path $Root "logs\$Game"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$Summary = Join-Path $LogDir 'summary.md'
$History = Join-Path $LogDir 'history.tsv'
# Plain cmdlets and arrays only: the work PC runs PowerShell in Constrained
# Language Mode, which blocks .NET types and static method calls.
$script:SummaryLines = @()
# Logs this invocation wrote; each gets a final "# stage done" line so watch.ps1
# knows the stage is over (even when it failed).
$script:StageLogs = @()

function Say([string] $Text) {
    Write-Host $Text
    $script:SummaryLines += $Text
}

function Add-History([string] $StageName, [int] $Code, [string] $Note) {
    if ($DryRun) { return }
    if (-not (Test-Path -LiteralPath $History)) {
        Set-Content -LiteralPath $History -Value "time`tstage`texit`tnote" -Encoding UTF8
    }
    $clean = ($Note -replace "[`t`r`n]+", ' ').Trim()
    if ($clean.Length -gt 300) { $clean = $clean.Substring(0, 300) + '...' }
    Add-Content -LiteralPath $History -Value "$(Get-Date -Format s)`t$StageName`t$Code`t$clean" -Encoding UTF8
}

# Runs a native command with all output going to $LogFile only. Returns exit code.
function Invoke-Logged([string] $LogFile, [string] $File, [string[]] $Arguments) {
    $line = "& `"$File`" $($Arguments -join ' ')"
    if ($DryRun) { Say "  would run: $line"; Say "  log: $LogFile"; return 0 }
    Set-Content -LiteralPath $LogFile -Value "# $line`n# started $(Get-Date -Format o)" -Encoding UTF8
    if ($script:StageLogs -notcontains $LogFile) { $script:StageLogs += $LogFile }
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $File @Arguments *>> $LogFile
    $code = $LASTEXITCODE
    $ErrorActionPreference = $old
    Add-Content -LiteralPath $LogFile -Value "# exit code $code at $(Get-Date -Format o)" -Encoding UTF8
    return [int]$code
}

function Require-Path([string] $Path, [string] $What) {
    if (-not (Test-Path -LiteralPath $Path)) { throw "$What not found: $Path" }
}

# A CMake build folder remembers the absolute source path. When the USB drive
# comes back under another letter (J: at home, F: at work) CMake refuses it.
# Move such a folder aside (never delete) so a clean configure can run.
function Reset-StaleBuildDir {
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cache)) { return }
    $homeLine = Select-String -LiteralPath $cache -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' | Select-Object -First 1
    if (-not $homeLine) { return }
    $cached = ($homeLine.Matches[0].Groups[1].Value -replace '/', '\').TrimEnd('\')
    $current = ($GameDir -replace '/', '\').TrimEnd('\')
    if ($cached -ieq $current) { return }
    $aside = "$BuildDir-stale-$Stamp"
    Say "  build folder was configured at $cached; moving it to $(Split-Path -Leaf $aside)"
    if (-not $DryRun) { Move-Item -LiteralPath $BuildDir -Destination $aside }
}

# --- Stages -----------------------------------------------------------------
function Invoke-Regen {
    Say "## regen ($Game)"
    Require-Path $Recomp 'psp_recomp.exe (build the framework tools first)'
    Require-Path $Eboot 'Decrypted EBOOT'
    $log = Join-Path $LogDir "$Stamp-regen.log"
    $code = Invoke-Logged $log $Recomp @($Eboot, '--auto', $CorpusNew, '0x08804000', '0x8000')
    $report = Join-Path $CorpusNew 'auto_codegen_report.json'
    if ($code -eq 0 -and (Test-Path -LiteralPath $report)) {
        $r = Get-Content -LiteralPath $report -Raw | ConvertFrom-Json
        Say "  OK: $($r.translation_units) units, $($r.unique_emitted_instructions) instructions -> $CorpusNew"
        $script:Corpus = $CorpusNew
    } elseif (-not $DryRun) {
        Say "  FAILED (exit $code). Last lines of ${log}:"
        Get-Content -LiteralPath $log -Tail 15 | ForEach-Object { Say "    $_" }
    }
    Add-History 'regen' $code "corpus=$CorpusNew"
    return $code
}

function Invoke-Build {
    Say "## build ($Game -> $($g.Target))"
    Say "  corpus: $Corpus"
    Require-Path (Join-Path $Corpus 'generated_registry.cpp') 'Generated corpus'
    Reset-StaleBuildDir
    $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
    if (-not $cmake) {
        # CMake ships inside Visual Studio even when it is not on PATH.
        $vs = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending | Select-Object -First 1
        if ($vs) { $cmake = $vs.FullName } else { throw 'cmake not found on PATH or in Visual Studio' }
    }
    $cfg = @('-S', $GameDir, '-B', $BuildDir, "-D$($g.CorpusVar)=$($Corpus -replace '\\','/')", '-DPSPRECOMP_MSVC_MP_JOBS=1')
    foreach ($k in $g.Extra.Keys) {
        $p = Join-Path $DataDir $g.Extra[$k]
        if (Test-Path -LiteralPath $p) { $cfg += "-D$k=$($p -replace '\\','/')" }
    }
    $log = Join-Path $LogDir "$Stamp-build.log"
    $code = Invoke-Logged $log $cmake $cfg
    if ($code -eq 0) {
        if (-not $DryRun) { Add-Content -LiteralPath $log -Value "`n# ---- build ----" -Encoding UTF8 }
        $buildArgs = @('--build', $BuildDir, '--config', 'Release', '--target', $g.Target, '--parallel', '2')
        if ($DryRun) { $code = Invoke-Logged $log $cmake $buildArgs }
        else {
            $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
            & $cmake @buildArgs *>> $log
            $code = $LASTEXITCODE; $ErrorActionPreference = $old
            Add-Content -LiteralPath $log -Value "# exit code $code at $(Get-Date -Format o)" -Encoding UTF8
        }
    }
    $note = "log=$(Split-Path -Leaf $log)"
    if (-not $DryRun) {
        $errors = Select-String -LiteralPath $log -Pattern ': (fatal )?error [A-Z]+\d+' |
            ForEach-Object { $_.Line.Trim() -replace '\s*\[[^\]]+\.vcxproj\]$', '' } | Select-Object -Unique
        if ($code -eq 0) { Say "  OK: built $($g.Target).exe" }
        else {
            Say "  FAILED (exit $code): $(@($errors).Count) distinct errors. First ones:"
            $errors | Select-Object -First 10 | ForEach-Object { Say "    $_" }
            if (-not $errors) { Get-Content -LiteralPath $log -Tail 15 | ForEach-Object { Say "    $_" } }
            $files = $errors | ForEach-Object { if ($_ -match '(generated_unit_\d+)\.cpp') { $Matches[1] } } | Select-Object -Unique
            if ($files) { Say "  generated units with errors: $($files -join ' ')" }
            $note = "$(@($errors).Count) errors; first: $(@($errors)[0])"
        }
        Say "  full log: $log"
    }
    Add-History 'build' $code $note
    return $code
}

function Invoke-Run {
    Say "## run ($Game)"
    $exe = Join-Path $BuildDir "Release\$($g.Target).exe"
    if (-not $DryRun) { Require-Path $exe 'Bring-up exe (run -Stage build first)' }
    Require-Path $Eboot 'Decrypted EBOOT'
    Require-Path $Disc 'Extracted disc root'
    $vars = @{} + $Env
    if ($Trace) {
        $vars['PSPRECOMP_TRACE'] = '1'; $vars['PSPRECOMP_THREAD_DIAG'] = '1'
        if ($Game -eq 'pw') { $vars['PSPRECOMP_KJFS_TRACE'] = '1' }
    }
    foreach ($k in $vars.Keys) { Say "  env $k=$($vars[$k])"; if (-not $DryRun) { Set-Item -Path "env:$k" -Value $vars[$k] } }
    $log = Join-Path $LogDir "$Stamp-run.log"
    $code = Invoke-Logged $log $exe @($Eboot, $Disc, "$MaxDispatch")
    $note = "log=$(Split-Path -Leaf $log)"
    if (-not $DryRun) {
        $meaning = switch ($code) {
            0 { 'runtime stop (deadlock or dispatch budget used) - NOT a missing HLE' }
            3 { 'missing HLE import - implement the handler named below' }
            1 { 'exception: guest bad memory access (see STOP line) or a host error' }
            default { 'unexpected exit code' }
        }
        Say "  exit $code = $meaning"
        $stops = Select-String -LiteralPath $log -Pattern 'Missing HLE import|bring-up failed|Runtime stopped|deadlock|outside PSP RAM' |
            Select-Object -Last 3 | ForEach-Object { $_.Line.Trim() }
        foreach ($s in $stops) { Say "  STOP: $s" }
        $last = "$(@($stops)[-1])"
        if ($last -match 'invalid internal function entry|no generated entry|unregistered entry') {
            $pc = if ($last -match 'at (0x[0-9A-Fa-f]{8})') { $Matches[1] } else { '<pc>' }
            Say "  kind: UNLIFTED CODE at $pc - a codegen/seed gap, not a deadlock and not an HLE."
            Say "        Next: .\psp.ps1 lifted $pc -Game $Game  (then fix codegen, regen, rebuild)"
        } elseif ($last -match 'Dispatch limit reached') {
            Say '  kind: BUDGET USED - not proof of a main loop. Often a spin-wait: sleep, poll a flag,'
            Say '        repeat, waiting for a thread or IO that never finishes. Rerun with -Trace and'
            Say '        check which thread should set the flag (thread create/start/wait lines).'
        } elseif ($last -match 'Unsupported Allegrex instruction') {
            Say '  kind: UNSUPPORTED INSTRUCTION - decoder/lowering gap in psp-native-runtime, not an HLE.'
        }
        if ($stops) { $note = @($stops)[-1] }
        Say '  last 12 lines:'
        Get-Content -LiteralPath $log -Tail 12 | ForEach-Object { Say "    $_" }
        Say "  full log: $log ($('{0:N1}' -f ((Get-Item -LiteralPath $log).Length / 1MB)) MB)"
    }
    Add-History 'run' $code $note
    return $code
}

# --- Main -------------------------------------------------------------------
Say "# $($g.Name) - $Stage - $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Say "workspace: $Root"
if (-not $DryRun) { Say "live output: .\psp.ps1 watch -Game $Game (in another terminal)" }

# Ends each log written so far with the marker watch.ps1 waits for.
function Close-StageLogs {
    foreach ($l in $script:StageLogs) { Add-Content -LiteralPath $l -Value '# stage done' -Encoding UTF8 }
    $script:StageLogs = @()
}

$exit = 0
try {
    if ($Stage -eq 'regen') { $exit = Invoke-Regen }
    if ($Stage -eq 'build') { $exit = Invoke-Build }
    if ($Stage -eq 'run') { $exit = Invoke-Run }
    if ($Stage -eq 'all') {
        $exit = Invoke-Build
        Close-StageLogs
        if ($exit -eq 0) { $exit = Invoke-Run }
    }
} catch {
    Say "ERROR: $($_.Exception.Message)"
    $exit = 1
} finally {
    Close-StageLogs
}
if (-not $DryRun) { Set-Content -LiteralPath $Summary -Value $script:SummaryLines -Encoding UTF8 }
Write-Host "summary: $Summary"
exit $exit
