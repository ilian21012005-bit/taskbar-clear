#Requires -Version 5.1
Set-StrictMode -Version Latest

function Get-VisualCleanRegistrySpec {
    $items = @(
        @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VisualEffects'; Name = 'VisualFXSetting'; Type = 'DWord'; Value = 2; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'UserPreferencesMask'; Type = 'Binary'; Value = ([byte[]](0x90, 0x92, 0x07, 0x80, 0x10, 0x00, 0x00, 0x00)); OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Control Panel\Desktop\WindowMetrics'; Name = 'MinAnimate'; Type = 'String'; Value = '0'; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'DragFullWindows'; Type = 'String'; Value = '0'; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'MenuShowDelay'; Type = 'String'; Value = '0'; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; Name = 'TaskbarAnimations'; Type = 'DWord'; Value = 0; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; Name = 'ListviewAlphaSelect'; Type = 'DWord'; Value = 0; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; Name = 'ListviewShadow'; Type = 'DWord'; Value = 0; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Software\Microsoft\Windows\DWM'; Name = 'EnableAeroPeek'; Type = 'DWord'; Value = 0; OnlyIfMissingOrZero = $false },
        @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'; Name = 'EnableTransparency'; Type = 'DWord'; Value = 1; OnlyIfMissingOrZero = $true }
    )

    $visualEffectKeys = @(
        'AnimateMinMax', 'ComboBoxAnimation', 'ControlAnimations', 'CursorShadow',
        'DragFullWindows', 'DropShadow', 'ListBoxSmoothScrolling', 'ListviewAlphaSelect',
        'ListviewShadow', 'MenuAnimation', 'SelectionFade', 'TaskbarAnimations', 'TooltipAnimation'
    )
    foreach ($effect in $visualEffectKeys) {
        $items += @{
            Path = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VisualEffects\$effect"
            Name = 'DefaultApplied'
            Type = 'DWord'
            Value = 0
            OnlyIfMissingOrZero = $false
        }
    }
    return $items
}

function ConvertTo-VisualBackupValue {
    param(
        $Value,
        [ValidateSet('String', 'DWord', 'Binary')][string]$Type = 'String'
    )

    if ($null -eq $Value) { return $null }
    if ($Type -eq 'Binary' -or $Value -is [byte[]]) {
        return [Convert]::ToBase64String([byte[]]$Value)
    }
    return $Value
}

function ConvertFrom-VisualBackupValue {
    param(
        $Value,
        [ValidateSet('String', 'DWord', 'Binary')][string]$Type
    )

    if ($null -eq $Value) { return $null }
    switch ($Type) {
        'Binary' { return [Convert]::FromBase64String([string]$Value) }
        'DWord'  { return [int]$Value }
        default  { return [string]$Value }
    }
}

function Invoke-VisualRefresh {
    param([bool]$EnableEffects = $false)

    if (-not ([System.Management.Automation.PSTypeName]'NativeVisualRefresh').Type) {
        Add-Type @"
using System;
using System.Runtime.InteropServices;
[StructLayout(LayoutKind.Sequential)]
public struct ANIMATIONINFO {
    public uint cbSize;
    public int iMinAnimate;
}
public static class NativeVisualRefresh {
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SystemParametersInfo(uint uiAction, uint uiParam, IntPtr pvParam, uint fWinIni);
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SystemParametersInfo(uint uiAction, uint uiParam, ref ANIMATIONINFO pvParam, uint fWinIni);
}
"@ | Out-Null
    }

    $uiEffectsVal = if ($EnableEffects) { [IntPtr]1 } else { [IntPtr]::Zero }
    [void][NativeVisualRefresh]::SystemParametersInfo(0x103F, 0, $uiEffectsVal, 0x03)

    $anim = New-Object ANIMATIONINFO
    $anim.cbSize = 8
    $anim.iMinAnimate = if ($EnableEffects) { 1 } else { 0 }
    [void][NativeVisualRefresh]::SystemParametersInfo(0x0049, 8, [ref]$anim, 0x03)
}

function New-DefaultVisualRegOps {
    return @{
        Read = {
            param([string]$Path, [string]$Name)
            if (-not (Test-Path -LiteralPath $Path)) { return $null }
            try {
                $item = Get-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction Stop
                return $item.$Name
            }
            catch {
                return $null
            }
        }
        Write = {
            param([string]$Path, [string]$Name, $Value, [string]$Type)
            if (-not (Test-Path -LiteralPath $Path)) {
                New-Item -Path $Path -Force | Out-Null
            }
            New-ItemProperty -Path $Path -Name $Name -PropertyType $Type -Value $Value -Force | Out-Null
        }
        Remove = {
            param([string]$Path, [string]$Name)
            if (Test-Path -LiteralPath $Path) {
                Remove-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction SilentlyContinue
            }
        }
        Refresh = {
            param([bool]$EnableEffects)
            Invoke-VisualRefresh -EnableEffects:$EnableEffects
        }
    }
}

function Test-VisualValueEqual {
    param(
        $Current,
        $Expected,
        [ValidateSet('String', 'DWord', 'Binary')][string]$Type
    )

    if ($null -eq $Current) { return $false }
    switch ($Type) {
        'Binary' {
            if ($Current -isnot [array] -or $Expected -isnot [array]) { return $false }
            if ($Current.Length -ne $Expected.Length) { return $false }
            try {
                for ($i = 0; $i -lt $Current.Length; $i++) {
                    if ([byte]$Current[$i] -ne [byte]$Expected[$i]) { return $false }
                }
                return $true
            }
            catch {
                return $false
            }
        }
        'DWord'  { return ([int]$Current -eq [int]$Expected) }
        default  { return ([string]$Current -eq [string]$Expected) }
    }
}

function Invoke-VisualCleanApply {
    param(
        [Parameter(Mandatory)][string]$BackupPath,
        [switch]$SkipBackup,
        [switch]$ForceBackup,
        [switch]$OnlyIfChanged,
        [hashtable]$RegOps
    )

    if (-not $RegOps) { $RegOps = New-DefaultVisualRegOps }
    $specs = Get-VisualCleanRegistrySpec
    $backupWritten = $false

    if (-not $SkipBackup -and ($ForceBackup -or -not (Test-Path -LiteralPath $BackupPath))) {
        $dir = Split-Path -Parent $BackupPath
        if ($dir -and -not (Test-Path -LiteralPath $dir)) {
            New-Item -ItemType Directory -Path $dir -Force | Out-Null
        }
        $entries = foreach ($spec in $specs) {
            $raw = & $RegOps.Read $spec.Path $spec.Name
            @{
                Path   = $spec.Path
                Name   = $spec.Name
                Type   = $spec.Type
                Exists = ($null -ne $raw)
                Value  = ConvertTo-VisualBackupValue -Value $raw -Type $spec.Type
            }
        }
        $backup = [ordered]@{
            SavedAt = (Get-Date).ToString('o')
            Values  = @($entries)
        }
        $backup | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $BackupPath -Encoding UTF8
        $backupWritten = $true
    }

    $changedCount = 0
    foreach ($spec in $specs) {
        if ($spec.OnlyIfMissingOrZero) {
            $cur = & $RegOps.Read $spec.Path $spec.Name
            if ($null -eq $cur -or [int]$cur -eq 0) {
                & $RegOps.Write $spec.Path $spec.Name $spec.Value $spec.Type
                $changedCount++
            }
        }
        elseif ($OnlyIfChanged) {
            $cur = & $RegOps.Read $spec.Path $spec.Name
            if (-not (Test-VisualValueEqual -Current $cur -Expected $spec.Value -Type $spec.Type)) {
                & $RegOps.Write $spec.Path $spec.Name $spec.Value $spec.Type
                $changedCount++
            }
        }
        else {
            & $RegOps.Write $spec.Path $spec.Name $spec.Value $spec.Type
            $changedCount++
        }
    }

    $refreshed = $false
    if (-not $OnlyIfChanged -or $changedCount -gt 0) {
        & $RegOps.Refresh $false
        $refreshed = $true
    }
    return [PSCustomObject]@{
        BackupWritten = $backupWritten
        AppliedCount  = $specs.Count
        ChangedCount  = $changedCount
        Refreshed     = $refreshed
    }
}

function Invoke-VisualCleanRestore {
    param(
        [Parameter(Mandatory)][string]$BackupPath,
        [hashtable]$RegOps
    )

    if (-not (Test-Path -LiteralPath $BackupPath)) {
        throw "Sauvegarde introuvable : $BackupPath. Lance apply-visual-clean.ps1 d'abord."
    }
    if (-not $RegOps) { $RegOps = New-DefaultVisualRegOps }

    $backup = Get-Content -LiteralPath $BackupPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $allowedSpecs = @{}
    foreach ($spec in (Get-VisualCleanRegistrySpec)) {
        $allowedSpecs["$($spec.Path)|$($spec.Name)"] = $spec.Type
    }

    # Passe 1 (sans effet de bord) : valider toutes les entrees et deserialiser les valeurs avant toute mutation.
    $plannedOps = New-Object System.Collections.Generic.List[hashtable]
    foreach ($entry in @($backup.Values)) {
        $entryPath = [string]$entry.Path
        $entryName = [string]$entry.Name
        $entryKey = "$entryPath|$entryName"
        if (-not $allowedSpecs.ContainsKey($entryKey)) {
            throw "Entree registre non autorisee dans la sauvegarde : $entryPath ($entryName)"
        }
        $expectedType = $allowedSpecs[$entryKey]
        if ([string]$entry.Type -ne $expectedType) {
            throw "Type registre inattendu dans la sauvegarde pour $entryPath ($entryName) : $($entry.Type)"
        }

        $hasExists = ($null -ne $entry.PSObject.Properties['Exists'])
        $exists = if ($hasExists) { [bool]$entry.Exists } else { ($null -ne $entry.Value) }

        if (-not $exists -or $null -eq $entry.Value) {
            $plannedOps.Add(@{ Action = 'Remove'; Path = $entryPath; Name = $entryName })
        }
        else {
            $val = ConvertFrom-VisualBackupValue -Value $entry.Value -Type $expectedType
            $plannedOps.Add(@{ Action = 'Write'; Path = $entryPath; Name = $entryName; Value = $val; Type = $expectedType })
        }
    }

    # Passe 2 : appliquer les mutations validees.
    $restored = 0
    $removed = 0
    foreach ($op in $plannedOps) {
        if ($op.Action -eq 'Remove') {
            & $RegOps.Remove $op.Path $op.Name
            $removed++
        }
        else {
            & $RegOps.Write $op.Path $op.Name $op.Value $op.Type
            $restored++
        }
    }

    & $RegOps.Refresh $true
    return [PSCustomObject]@{
        Restored = $restored
        Removed  = $removed
        SavedAt  = $backup.SavedAt
    }
}
