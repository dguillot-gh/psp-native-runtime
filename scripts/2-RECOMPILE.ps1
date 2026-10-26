[CmdletBinding()]
param([Parameter(Mandatory=$true)][string] $GameId, [switch] $DryRun)
& (Join-Path $PSScriptRoot 'RUN-GAME.ps1') -GameId $GameId -Stage recompile -DryRun:$DryRun
