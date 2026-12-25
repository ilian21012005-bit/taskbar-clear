#Requires -Version 5.1
# Ajoute une exclusion Defender ciblee sur bin\inject-once.exe et bin\TaskbarClear.dll.
#MustRunAsAdmin
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host 'Elevation admin requise pour l exclusion Defender...'
    $self = $MyInvocation.MyCommand.Path
    $quotedSelf = '"' + ($self -replace '"', '\"') + '"'
    $proc = Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $quotedSelf) -Wait -PassThru
    exit $proc.ExitCode
}

$here = (Resolve-Path -LiteralPath (Split-Path -Parent $MyInvocation.MyCommand.Path)).Path
. (Join-Path $here 'scripts\lib.ps1')

$binPath = (Resolve-Path -LiteralPath (Join-Path $here 'bin')).Path
if (-not (Test-SubPath -ChildPath $binPath -ParentDir $here)) {
    throw "Chemin bin invalide : $binPath"
}

$targets = @(
    (Join-Path $binPath 'inject-once.exe'),
    (Join-Path $binPath 'TaskbarClear.dll')
)
foreach ($target in $targets) {
    if (-not (Test-SubPath -ChildPath $target -ParentDir $binPath)) {
        throw "Chemin cible invalide : $target"
    }
    if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
        throw "Fichier binaire introuvable : $target"
    }
}

$pref = Get-MpPreference
foreach ($target in $targets) {
    if ($pref.ExclusionPath -contains $target) {
        Write-Host "Exclusion deja presente : $target"
    }
    else {
        Add-MpPreference -ExclusionPath $target
        Write-Host "Exclusion Defender ajoutee : $target"
    }
}
Write-Host 'Les binaires TaskbarClear ne seront plus mis en quarantaine au demarrage.'
