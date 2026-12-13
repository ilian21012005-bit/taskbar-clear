#Requires -Version 5.1
[CmdletBinding()]
param(
    [switch]$RestoreDefaults,
    [switch]$RestartExplorer
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
. (Join-Path $root 'scripts\lib.ps1')

$taskName = 'VisualClean-Once'
Remove-ScheduledTaskSafe -TaskName $taskName
Write-Host "Tache supprimee : $taskName"

if ($RestoreDefaults) {
    $restoreScript = Join-Path $here 'restore-visual-clean.ps1'
    if (-not (Test-Path -LiteralPath $restoreScript)) {
        throw "Script introuvable : $restoreScript"
    }
    $restoreArgs = @{}
    if ($RestartExplorer) { $restoreArgs['RestartExplorer'] = $true }
    & $restoreScript @restoreArgs
}
