[CmdletBinding()]
param([Parameter(Mandatory=$true)][string] $GameId)
$log = Join-Path (Split-Path -Parent $PSScriptRoot) "logs\$GameId\latest.log"
if (-not (Test-Path -LiteralPath $log)) { throw "No log found: $log" }
Get-Content -LiteralPath $log -Wait -Tail 40
