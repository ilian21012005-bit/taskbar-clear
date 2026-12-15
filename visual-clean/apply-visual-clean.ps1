#Requires -Version 5.1
# Applique un profil visuel "perf" natif : desactive animations et effets superflus.
[CmdletBinding()]
param(
    [switch]$RestartExplorer,
    [switch]$SkipBackup,
    [switch]$ForceBackup,
    [switch]$OnlyIfChanged
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
. (Join-Path $root 'scripts\lib.ps1')
. (Join-Path $here 'visual-clean-core.ps1')

$backupPath = Join-Path (Join-Path $env:LOCALAPPDATA 'transparent-taskbar') 'visual-clean-backup.json'
$res = Invoke-VisualCleanApply -BackupPath $backupPath -SkipBackup:$SkipBackup -ForceBackup:$ForceBackup -OnlyIfChanged:$OnlyIfChanged

if ($res.BackupWritten) {
    Write-Host "Sauvegarde : $backupPath"
}
Write-Host ''
Write-Host 'Profil visuel perf applique (animations/ombres/Peek OFF, transparence conservee).'

if ($RestartExplorer) {
    Write-Host 'Redemarrage Explorer...'
    Restart-ExplorerSafe -DelayMs 800
}
else {
    Write-Host 'Astuce : deconnexion/reconnexion ou -RestartExplorer pour tout appliquer immediatement.'
}
