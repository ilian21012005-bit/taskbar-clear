#Requires -Version 5.1
# Supprime les taches. Pour restaurer le fond opaque: -RestartExplorer
[CmdletBinding()]
param(
    [switch]$RestartExplorer
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here 'scripts\lib.ps1')

foreach ($taskName in @('TransparentTaskbar-Once', 'TransparentTaskbar-Unlock')) {
    Remove-ScheduledTaskSafe -TaskName $taskName
    Write-Host "Tache supprimee : $taskName"
}

if ($RestartExplorer) {
    Write-Host 'Redemarrage Explorer...'
    Restart-ExplorerSafe -DelayMs 2000
    Write-Host 'Explorer relance. TaskbarClear.dll dechargee.'
}
else {
    Write-Host 'Pour enlever le Clear: .\uninstall-task.ps1 -RestartExplorer'
}
