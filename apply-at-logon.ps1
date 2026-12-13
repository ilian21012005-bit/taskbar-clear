#Requires -Version 5.1
# Wrapper logon compatible : delegue retry et rotation de log a inject-once / scripts/lib.ps1.
[CmdletBinding()]
param(
    [int]$MaxAttempts = 3,
    [int]$RetryDelaySeconds = 12
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$here = (Resolve-Path -LiteralPath (Split-Path -Parent $MyInvocation.MyCommand.Path)).Path
. (Join-Path $here 'scripts\lib.ps1')

$exe = Join-Path $here 'bin\inject-once.exe'
$expectedBin = Join-Path $here 'bin'
$stateDir = Join-Path $env:LOCALAPPDATA 'transparent-taskbar'
$logPath = Join-Path $stateDir 'inject-at-logon.log'

function Write-Log([string]$Message) {
    if (-not (Test-Path -LiteralPath $stateDir)) {
        New-Item -ItemType Directory -Path $stateDir -Force | Out-Null
    }
    Rotate-LogFile -Path $logPath -MaxBytes 65536 -KeepLines 100
    Add-Content -LiteralPath $logPath -Value ('{0}  {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $Message) -Encoding UTF8
}

try {
    if (-not (Test-Path -LiteralPath $exe)) {
        throw "inject-once.exe introuvable : $exe (Defender en quarantaine ?)"
    }

    $resolvedExe = (Resolve-Path -LiteralPath $exe).Path
    if (-not (Test-SubPath -ChildPath $resolvedExe -ParentDir $expectedBin)) {
        throw "Chemin inject-once.exe inattendu : $resolvedExe"
    }

    $code = Invoke-WithRetry -MaxAttempts $MaxAttempts -RetryDelaySeconds $RetryDelaySeconds -Action {
        param([int]$attempt)
        $output = (& $resolvedExe 2>&1 | Out-String).Trim()
        $rc = [int]$LASTEXITCODE
        Write-Log ("attempt={0}/{1} exit={2} {3}" -f $attempt, $MaxAttempts, $rc, ($output -replace '\s+', ' '))
        return $rc
    }
    exit $code
}
catch {
    Write-Log ("ERREUR: {0}" -f $_.Exception.Message)
    exit 1
}
