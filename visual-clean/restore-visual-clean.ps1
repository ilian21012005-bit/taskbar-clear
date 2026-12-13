#Requires -Version 5.1
# Restaure les reglages visuels depuis la sauvegarde locale.
[CmdletBinding()]
param(
    [switch]$RestartExplorer
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
. (Join-Path $root 'scripts\lib.ps1')
. (Join-Path $here 'visual-clean-core.ps1')

$backupPath = Join-Path (Join-Path $env:LOCALAPPDATA 'transparent-taskbar') 'visual-clean-backup.json'
$res = Invoke-VisualCleanRestore -BackupPath $backupPath
Write-Host "Restaure $($res.Restored) valeur(s), supprime $($res.Removed) valeur(s) depuis $($res.SavedAt)."

if ($RestartExplorer) {
    Write-Host 'Redemarrage Explorer...'
    Restart-ExplorerSafe -DelayMs 800
}
