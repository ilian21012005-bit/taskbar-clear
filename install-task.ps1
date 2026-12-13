#Requires -Version 5.1
# Planifie l'injection TaskbarClear a l'ouverture de session (+5 s) et au deverrouillage (+5 s).
# Execute directement bin\inject-once.exe --logon (zero process PowerShell au boot/unlock).
[CmdletBinding()]
param(
    [switch]$SkipDefenderExclusion
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here 'scripts\lib.ps1')

$exe = Join-Path $here 'bin\inject-once.exe'
$dll = Join-Path $here 'bin\TaskbarClear.dll'
$taskLogon = 'TransparentTaskbar-Once'
$taskUnlock = 'TransparentTaskbar-Unlock'

if (-not (Test-Path -LiteralPath $exe)) {
    throw "inject-once.exe introuvable : $exe. Restaure depuis git ou lance native\build.ps1."
}
if (-not (Test-Path -LiteralPath $dll)) {
    throw "TaskbarClear.dll introuvable : $dll"
}

if (-not $SkipDefenderExclusion) {
    Write-Host 'Important : Windows Defender peut mettre inject-once.exe en quarantaine (faux positif).'
    Write-Host 'Lance add-defender-exclusion.ps1 en admin avant le prochain reboot.'
    Write-Host ''
}

Remove-ScheduledTaskSafe -TaskName $taskLogon
$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
$action = New-ScheduledTaskAction -Execute $exe -Argument '--logon' -WorkingDirectory (Split-Path -Parent $exe)
$logonTrigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$logonTrigger.Delay = 'PT5S'
$settings = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -StartWhenAvailable `
    -ExecutionTimeLimit (New-TimeSpan -Minutes 2) `
    -MultipleInstances IgnoreNew `
    -Hidden

Register-ScheduledTask `
    -TaskName $taskLogon `
    -Action $action `
    -Trigger @($logonTrigger) `
    -Principal $principal `
    -Settings $settings `
    -Description 'Injecte TaskbarClear.dll dans explorer.exe au logon (+5s), puis se termine.' `
    -Force `
    | Out-Null

$userId = if ($env:USERDOMAIN) { "$env:USERDOMAIN\$env:USERNAME" } else { $env:USERNAME }
$unlockXml = Format-UnlockTaskXml `
    -Description 'Re-injecte TaskbarClear apres deverrouillage session si necessaire (+5s).' `
    -UserId $userId `
    -Command $exe `
    -Arguments '--logon' `
    -WorkingDirectory (Split-Path -Parent $exe) `
    -Delay 'PT5S'

Remove-ScheduledTaskSafe -TaskName $taskUnlock
Register-ScheduledTask -TaskName $taskUnlock -Xml $unlockXml -Force | Out-Null

Write-Host ("Taches installees : {0}, {1}" -f $taskLogon, $taskUnlock)
Write-Host 'Declencheurs    : logon +5s, deverrouillage session +5s (natif sans PowerShell)'
Write-Host 'RunLevel        : Limited'
Write-Host 'Journal logon   : %LOCALAPPDATA%\transparent-taskbar\inject-at-logon.log'
