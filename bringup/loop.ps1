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

  Start it from the terminal where `claude` already talks to the local model (same env vars).
  Keep "PSP: watch pw" / "PSP: watch bbs" open to see the builds and runs. Each session's full
  transcript goes to logs\sessions\<time>-<session>.jsonl.

  Permissions: edits are accepted, PowerShell/Bash/sub-agents are allowed, `git push` is blocked.
  Nobody is there to approve a prompt, so anything not allowed simply fails for the model.

.EXAMPLE
  .\psp.ps1 loop                 # up to 3 sessions
  .\psp.ps1 loop -Max 6
  .\psp.ps1 loop -DryRun         # show the next session and the claude command, run nothing
#>
[CmdletBinding()]
param(
    [int] $Max = 3,
    [string] $Claude = 'claude',
    [switch] $DryRun
)
. "$PSScriptRoot\common.ps1"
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
            if ($evt.type -eq 'assistant') {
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
