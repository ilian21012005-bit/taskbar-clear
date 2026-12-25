#Requires -Version 5.1
Set-StrictMode -Version Latest

function Test-SubPath {
    param(
        [AllowEmptyString()][string]$ChildPath,
        [AllowEmptyString()][string]$ParentDir
    )

    if ([string]::IsNullOrWhiteSpace($ChildPath) -or [string]::IsNullOrWhiteSpace($ParentDir)) {
        return $false
    }

    try {
        $childFull = [IO.Path]::GetFullPath($ChildPath)
        $parentFull = [IO.Path]::GetFullPath($ParentDir)
    }
    catch {
        return $false
    }

    $parentTrim = if ($parentFull.Length -gt 3) { $parentFull.TrimEnd('\', '/') } else { $parentFull }
    if ([string]::Equals($childFull, $parentTrim, [StringComparison]::OrdinalIgnoreCase)) {
        return $true
    }

    $parentPrefix = if ($parentTrim.EndsWith('\')) { $parentTrim } else { $parentTrim + '\' }
    return $childFull.StartsWith($parentPrefix, [StringComparison]::OrdinalIgnoreCase)
}

function Format-UnlockTaskXml {
    param(
        [Parameter(Mandatory)][string]$Description,
        [Parameter(Mandatory)][string]$UserId,
        [Parameter(Mandatory)][string]$Command,
        [Parameter(Mandatory)][string]$Arguments,
        [Parameter(Mandatory)][string]$WorkingDirectory,
        [string]$Delay = 'PT5S'
    )

    $descEsc = [Security.SecurityElement]::Escape($Description)
    $userEsc = [Security.SecurityElement]::Escape($UserId)
    $cmdEsc  = [Security.SecurityElement]::Escape($Command)
    $argEsc  = [Security.SecurityElement]::Escape($Arguments)
    $dirEsc  = [Security.SecurityElement]::Escape($WorkingDirectory)
    $delEsc  = [Security.SecurityElement]::Escape($Delay)

@"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.3" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>$descEsc</Description>
  </RegistrationInfo>
  <Triggers>
    <SessionStateChangeTrigger>
      <Enabled>true</Enabled>
      <Delay>$delEsc</Delay>
      <StateChange>SessionUnlock</StateChange>
      <UserId>$userEsc</UserId>
    </SessionStateChangeTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>$userEsc</UserId>
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <StartWhenAvailable>true</StartWhenAvailable>
    <ExecutionTimeLimit>PT2M</ExecutionTimeLimit>
    <Hidden>true</Hidden>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>$cmdEsc</Command>
      <Arguments>$argEsc</Arguments>
      <WorkingDirectory>$dirEsc</WorkingDirectory>
    </Exec>
  </Actions>
</Task>
"@
}

function Test-ScheduledTaskResultOk {
    param([long]$LastTaskResult)
    return ($LastTaskResult -eq 0 -or $LastTaskResult -eq 267011)
}

function Invoke-WithRetry {
    param(
        [int]$MaxAttempts = 3,
        [int]$RetryDelaySeconds = 12,
        [Parameter(Mandatory)][scriptblock]$Action,
        [scriptblock]$SleepFn
    )

    if ($MaxAttempts -lt 1) { $MaxAttempts = 1 }
    if ($RetryDelaySeconds -lt 0) { $RetryDelaySeconds = 0 }
    if (-not $SleepFn) {
        $SleepFn = { param([int]$s) if ($s -gt 0) { Start-Sleep -Seconds $s } }
    }

    $lastCode = 1
    for ($attempt = 1; $attempt -le $MaxAttempts; $attempt++) {
        $global:LASTEXITCODE = 0
        $res = & $Action $attempt
        if ($res -is [int]) {
            $lastCode = $res
        }
        elseif ($null -ne $LASTEXITCODE) {
            $lastCode = [int]$LASTEXITCODE
        }
        else {
            $lastCode = 1
        }

        if ($lastCode -eq 0) {
            return 0
        }
        if ($attempt -lt $MaxAttempts) {
            & $SleepFn $RetryDelaySeconds
        }
    }

    return $lastCode
}

function Rotate-LogFile {
    param(
        [Parameter(Mandatory)][string]$Path,
        [int]$MaxBytes = 65536,
        [int]$KeepLines = 100
    )

    if (-not (Test-Path -LiteralPath $Path)) {
        return
    }
    if ((Get-Item -LiteralPath $Path).Length -le $MaxBytes) {
        return
    }
    if ($KeepLines -le 0) {
        Set-Content -LiteralPath $Path -Value @() -Encoding UTF8
        return
    }
    $tail = @(Get-Content -LiteralPath $Path -Tail $KeepLines -ErrorAction SilentlyContinue)
    Set-Content -LiteralPath $Path -Value $tail -Encoding UTF8
}

function Remove-ScheduledTaskSafe {
    param([Parameter(Mandatory)][string]$TaskName)

    $existing = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
    if (-not $existing) {
        return
    }
    Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
    & schtasks.exe /Delete /TN $TaskName /F 2>$null | Out-Null
    if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) {
        throw "Impossible de supprimer la tache existante '$TaskName' (acces refuse). Relance ce script une fois en Administrateur pour remplacer l'ancienne tache."
    }
}

function Restart-ExplorerSafe {
    param([int]$DelayMs = 800)

    Stop-Process -Name explorer -Force -ErrorAction SilentlyContinue
    if ($DelayMs -gt 0) {
        Start-Sleep -Milliseconds $DelayMs
    }
    Start-Process explorer.exe
}

function Test-ChecksumManifest {
    param(
        [Parameter(Mandatory)][string]$ManifestPath,
        [Parameter(Mandatory)][string]$BinDir,
        [string[]]$RequiredFiles = @('inject-once.exe', 'TaskbarClear.dll')
    )

    $errors = New-Object System.Collections.Generic.List[string]
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $checked = 0

    if (-not (Test-Path -LiteralPath $ManifestPath)) {
        $errors.Add("Manifeste introuvable: $ManifestPath")
        return [PSCustomObject]@{ Ok = $false; Errors = @($errors); Checked = 0 }
    }

    $rawLines = @(Get-Content -LiteralPath $ManifestPath -ErrorAction Stop)
    foreach ($raw in $rawLines) {
        $line = $raw.Trim()
        if ($line -eq '' -or $line.StartsWith('#')) { continue }

        if ($line -notmatch '^([0-9a-fA-F]{64})\s+(.+)$') {
            $errors.Add("Ligne malformee dans CHECKSUMS.sha256: $line")
            continue
        }

        $expected = $Matches[1].ToLowerInvariant()
        $name = $Matches[2].Trim()

        if ($name.Contains('..') -or $name.Contains('\') -or $name.Contains('/')) {
            $errors.Add("Chemin invalide dans CHECKSUMS.sha256: $name")
            continue
        }

        if (-not $seen.Add($name)) {
            $errors.Add("Entree dupliquee dans CHECKSUMS.sha256: $name")
            continue
        }
        $checked++

        $path = Join-Path $BinDir $name
        if (-not (Test-SubPath -ChildPath $path -ParentDir $BinDir) -or -not (Test-Path -LiteralPath $path)) {
            $errors.Add("Manquant: $name")
            continue
        }

        $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -ne $expected) {
            $errors.Add("Hash mismatch: $name")
        }
    }

    if ($checked -eq 0) {
        $errors.Add('Manifeste vide (aucune entree SHA-256)')
    }

    foreach ($req in $RequiredFiles) {
        if (-not $seen.Contains($req)) {
            $errors.Add("Entree obligatoire manquante dans le manifeste: $req")
        }
    }

    return [PSCustomObject]@{
        Ok      = ($errors.Count -eq 0)
        Errors  = @($errors)
        Checked = $checked
    }
}
