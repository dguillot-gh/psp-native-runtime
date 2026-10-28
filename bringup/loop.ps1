<#
.SYNOPSIS
  Run SESSION-PLAN.md sessions back to back, each in a fresh Claude Code conversation.

.DESCRIPTION
  The model can't type /clear itself. Instead, each session is one `claude -p` run: a new
  conversation that gets NEXT-SESSION-PROMPT.md, does the DO NOW session, commits and exits.
  Then the loop starts the next one.

  It stops when:
    - every session is marked [x], or -Max sessions have run
    - a run ends and the first "## [ ]" session is the same one as before (no progress)
    - the session just marked [x] has "NEEDS REVIEW" in its Result line (a "Stop if" that waits
      for the work-PC review)
    - claude exits with an error, or you press Ctrl+C

  Local model: it uses the same connection as the Claude Code extension in VS Code. Before the
  first session it takes ANTHROPIC_* / CLAUDE_CODE_* variables from, in order:
    1. this terminal's environment (already set: kept as is)
    2. VS Code user settings "claudeCode.environmentVariables" (%APPDATA%\Code\User\settings.json)
    3. ~/.claude/settings.json "env" (claude reads that one itself; only reported here)
  It prints the endpoint and model it found, and refuses to start when none points to a local
  model, so a run never goes to the cloud by accident (-AllowCloud overrides). `claude` is found
  on PATH, in ~/.local/bin, or inside the VS Code extension (resources\native-binary).
  Run `.\psp.ps1 loop -Check` once first: one tiny prompt, prints which model answered.

  Keep "PSP: watch pw" / "PSP: watch bbs" open to see the builds and runs. Each session's full
  transcript goes to logs\sessions\<time>-<session>.jsonl.

  Permissions: edits are accepted, PowerShell/Bash/sub-agents are allowed, `git push` is blocked.
  Nobody is there to approve a prompt, so anything not allowed simply fails for the model.

.EXAMPLE
  .\psp.ps1 loop                 # up to 3 sessions
  .\psp.ps1 loop -Max 6
  .\psp.ps1 loop -DryRun         # show the next session, the model connection and the command
  .\psp.ps1 loop -Check          # one tiny prompt to the local model, then exit
#>
[CmdletBinding()]
param(
    [int] $Max = 3,
    [string] $Claude = '',
    [switch] $DryRun,
    [switch] $Check,
    [switch] $AllowCloud
)
. "$PSScriptRoot\common.ps1"

# --- claude executable: PATH, ~/.local/bin, or the copy bundled with the VS Code extension.
if (-not $Claude) {
    $cmd = Get-Command claude -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd) { $Claude = $cmd.Source }
}
if (-not $Claude) {
    $local = Join-Path $HOME '.local\bin\claude.exe'
    if (Test-Path -LiteralPath $local) { $Claude = $local }
}
if (-not $Claude) {
    foreach ($ext in @('.vscode\extensions', '.vscode-insiders\extensions', '.cursor\extensions')) {
        $dir = Join-Path $HOME $ext
        if (-not (Test-Path -LiteralPath $dir)) { continue }
        $found = Get-ChildItem -LiteralPath $dir -Directory -Filter 'anthropic.claude-code-*' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending |
            ForEach-Object { Join-Path $_.FullName 'resources\native-binary\claude.exe' } |
            Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if ($found) { $Claude = $found; break }
    }
}
if (-not $Claude) {
    Write-Host 'Could not find claude: not on PATH, not in ~/.local/bin, not in the VS Code extension.'
    Write-Host 'Pass it: .\psp.ps1 loop -Claude <full path to claude.exe>'
    exit 2
}

# --- Model connection: the same variables the VS Code extension uses.
$wanted = '^(ANTHROPIC_|CLAUDE_CODE_|API_TIMEOUT_MS$|DISABLE_)'
$source = 'terminal environment'
if (-not $env:ANTHROPIC_BASE_URL) {
    $source = ''
    foreach ($app in @('Code', 'Code - Insiders', 'Cursor')) {
        $settings = Join-Path $env:APPDATA "$app\User\settings.json"
        if (-not (Test-Path -LiteralPath $settings)) { continue }
        try { $json = Get-Content -LiteralPath $settings -Raw | ConvertFrom-Json -ErrorAction Stop }
        catch { Write-Host "  (couldn't parse $settings`: $($_.Exception.Message))"; continue }
        $vars = $json.'claudeCode.environmentVariables'
        if (-not $vars) { continue }
        foreach ($v in @($vars)) {
            if ($v.name -match $wanted) { Set-Item -Path "Env:$($v.name)" -Value "$($v.value)" }
        }
        if ($env:ANTHROPIC_BASE_URL) { $source = "VS Code settings ($app)"; break }
    }
}
if (-not $env:ANTHROPIC_BASE_URL) {
    $userSettings = Join-Path $HOME '.claude\settings.json'
    if (Test-Path -LiteralPath $userSettings) {
        try {
            $envBlock = (Get-Content -LiteralPath $userSettings -Raw | ConvertFrom-Json -ErrorAction Stop).env
            if ($envBlock -and $envBlock.ANTHROPIC_BASE_URL) {
                $source = '~/.claude/settings.json (claude applies it itself)'
                $env:ANTHROPIC_BASE_URL = $envBlock.ANTHROPIC_BASE_URL   # for the report and the local check
                if ($envBlock.ANTHROPIC_MODEL) { $env:ANTHROPIC_MODEL = $envBlock.ANTHROPIC_MODEL }
            }
        } catch { }
    }
}
$baseUrl = "$env:ANTHROPIC_BASE_URL"
$isLocal = $baseUrl -match '^https?://(localhost|127\.|0\.0\.0\.0|\[::1\]|10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|[^/.:]+(:\d+)?(/|$))'
Write-Host "claude: $Claude"
Write-Host "model:  $(if ($env:ANTHROPIC_MODEL) { $env:ANTHROPIC_MODEL } else { '(claude default)' })"
Write-Host "server: $(if ($baseUrl) { $baseUrl } else { '(none: Anthropic cloud)' })  [from $(if ($source) { $source } else { 'nowhere' })]"
if (-not $isLocal -and -not $AllowCloud) {
    Write-Host ''
    Write-Host 'No local model connection found, so this would go to the Anthropic cloud. Stopping.'
    Write-Host 'Fix one of these, the same values the VS Code extension uses for Qwen:'
    Write-Host '  - VS Code settings "claudeCode.environmentVariables": ANTHROPIC_BASE_URL (+ ANTHROPIC_MODEL, ANTHROPIC_AUTH_TOKEN)'
    Write-Host '  - or set them in this terminal: $env:ANTHROPIC_BASE_URL = ''http://localhost:<port>'''
    Write-Host '  - or start it with -AllowCloud if the cloud is really what you want.'
    exit 2
}

$plan = Join-Path $PspRoot 'SESSION-PLAN.md'
$promptFile = Join-Path $PspRoot 'NEXT-SESSION-PROMPT.md'
$sessionLogs = Join-Path $PspRoot 'logs\sessions'
if (-not (Test-Path -LiteralPath $sessionLogs)) { New-Item -ItemType Directory -Path $sessionLogs | Out-Null }

function Get-NextSession {
    $line = Select-String -LiteralPath $plan -Pattern '^## \[ \] ' | Select-Object -First 1
    if ($line) { return ($line.Line -replace '^## \[ \] ', '') }
    return $null
}

# Result line of a session heading that is now marked [x].
function Get-Result([string] $title) {
    $inside = $false
    foreach ($l in Get-Content -LiteralPath $plan) {
        if ($l -like '## *') { $inside = ($l -eq "## [x] $title"); continue }
        if ($inside -and $l -match 'Result:') { return $l }
    }
    return ''
}

# The prompt is everything below the HTML comment at the top of NEXT-SESSION-PROMPT.md.
$text = Get-Content -LiteralPath $promptFile -Raw
$end = $text.IndexOf('-->')
if ($end -ge 0) { $text = $text.Substring($end + 3) }
$text = $text.Trim() + @'


You are running unattended: a script starts one conversation per session, and nobody is there to
answer questions. Never ask; decide, or follow the plan's "Stop if". If you're blocked and need a
human, write it in NOTES.md, put "NEEDS REVIEW" in the session's Result line, mark it [x], commit,
and end. After "session done", end your reply: the script starts the next session.
'@

$claudeArgs = @('-p', '--permission-mode', 'acceptEdits',
    '--allowedTools', 'PowerShell', 'Bash', 'Read', 'Edit', 'Write', 'Glob', 'Grep', 'Agent', 'TodoWrite',
    '--disallowedTools', 'Bash(git push:*)', 'PowerShell(git push*)',
    '--output-format', 'stream-json', '--verbose')

if ($Check) {
    Write-Host "`nChecking: one tiny prompt..."
    $out = 'Reply with the single word OK.' | & $Claude -p --output-format stream-json --verbose 2>&1
    $model = ''; $reply = ''
    foreach ($line in @($out)) {
        try { $evt = "$line" | ConvertFrom-Json -ErrorAction Stop } catch { Write-Host "  $line"; continue }
        if ($evt.type -eq 'system' -and $evt.model) { $model = $evt.model }
        if ($evt.type -eq 'result') { $reply = "$($evt.result)" }
    }
    Write-Host "  answered by: $model"
    Write-Host "  reply: $reply"
    if ($LASTEXITCODE -ne 0 -or -not $reply) { Write-Host 'Check failed: see the lines above.'; exit 1 }
    Write-Host 'OK: the loop will use this model. Start it with .\psp.ps1 loop'
    exit 0
}

for ($i = 1; $i -le $Max; $i++) {
    $before = Get-NextSession
    if (-not $before) { Write-Host 'All sessions in SESSION-PLAN.md are marked [x]. Done.'; exit 0 }
    $stamp = Get-Date -Format 'yyyyMMdd-HHmm'
    $tag = ($before -split ' ', 2)[0]
    $log = Join-Path $sessionLogs "$stamp-$tag.jsonl"
    Write-Host "`n=== [$i/$Max] $(Get-Date -Format 'HH:mm') $before"
    Write-Host "    transcript: $(Get-RelPath $log)"
    if ($DryRun) { Write-Host "    would run: $Claude $($claudeArgs -join ' ')  (prompt on stdin, $($text.Length) chars)"; exit 0 }

    Push-Location $PspRoot
    try {
        # stream-json: one JSON event per line. Keep all of it in the log; show tool calls and the end.
        $text | & $Claude @claudeArgs 2>&1 | ForEach-Object {
            Add-Content -LiteralPath $log -Value $_
            try { $evt = $_ | ConvertFrom-Json -ErrorAction Stop } catch { return }
            if ($evt.type -eq 'system' -and $evt.subtype -eq 'init') {
                Write-Host "    model: $($evt.model)"
            } elseif ($evt.type -eq 'assistant') {
                foreach ($c in @($evt.message.content)) {
                    if ($c.type -eq 'tool_use') {
                        $what = if ($c.input.command) { "$($c.input.command)" } elseif ($c.input.file_path) { "$($c.input.file_path)" } else { '' }
                        if ($what.Length -gt 110) { $what = $what.Substring(0, 110) + '...' }
                        Write-Host "    $(Get-Date -Format 'HH:mm') $($c.name) $what"
                    }
                }
            } elseif ($evt.type -eq 'result') {
                $r = "$($evt.result)"
                if ($r.Length -gt 600) { $r = $r.Substring($r.Length - 600) }
                Write-Host "    --- end ($($evt.subtype)) ---`n$r"
            }
        }
        $code = $LASTEXITCODE
    } finally { Pop-Location }

    if ($code -ne 0) { Write-Host "claude exited with $code. Stopping."; exit $code }
    $after = Get-NextSession
    if ($after -eq $before) {
        Write-Host "No progress: '$before' is still the next session (not marked [x]). Stopping; see the transcript."
        exit 1
    }
    $result = Get-Result $before
    Write-Host "    $before -> $result"
    if ($result -match 'NEEDS REVIEW') { Write-Host 'Session asked for a review. Stopping.'; exit 0 }
}
Write-Host "`nRan $Max session(s). Next: $(Get-NextSession). Run .\psp.ps1 loop again to continue."
