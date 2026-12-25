#Requires -Version 5.1
# Planifie apply-visual-clean.ps1 a l'ouverture de session (+5 s), sans admin.
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
. (Join-Path $root 'scripts\lib.ps1')

$scriptPath = Join-Path $here 'apply-visual-clean.ps1'
$taskName = 'VisualClean-Once'

if (-not (Test-Path -LiteralPath $scriptPath)) {
    throw "Script introuvable : $scriptPath"
}

Remove-ScheduledTaskSafe -TaskName $taskName

$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
$action = New-ScheduledTaskAction `
    -Execute 'powershell.exe' `
    -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$scriptPath`" -SkipBackup -OnlyIfChanged" `
    -WorkingDirectory $here
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$trigger.Delay = 'PT5S'
$settings = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -StartWhenAvailable `
    -ExecutionTimeLimit (New-TimeSpan -Minutes 2) `
    -MultipleInstances IgnoreNew `
    -Hidden

Register-ScheduledTask `
    -TaskName $taskName `
    -Action $action `
    -Trigger @($trigger) `
    -Principal $principal `
    -Settings $settings `
    -Description 'Desactive animations et effets visuels superflus (registre HKCU, one-shot au logon).' `
    -Force `
    | Out-Null

Write-Host "Tache installee : $taskName (logon +5s, RunLevel Limited)"
