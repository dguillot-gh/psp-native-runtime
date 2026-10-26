[CmdletBinding()]
param([Parameter(Mandatory=$true)][string] $GameId, [int] $MaxDispatch = 300000, [switch] $DryRun)
& (Join-Path $PSScriptRoot 'RUN-GAME.ps1') -GameId $GameId -Stage all -MaxDispatch $MaxDispatch -DryRun:$DryRun
exit $LASTEXITCODE
