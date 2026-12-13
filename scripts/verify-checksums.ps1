#Requires -Version 5.1
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'lib.ps1')

$bin = Join-Path $root 'bin'
$manifest = Join-Path $bin 'CHECKSUMS.sha256'
$result = Test-ChecksumManifest -ManifestPath $manifest -BinDir $bin -RequiredFiles @('inject-once.exe', 'TaskbarClear.dll')

if ($result.Ok) {
    Write-Host "[OK] $($result.Checked) binaire(s) verifies"
    exit 0
}

foreach ($err in $result.Errors) {
    Write-Host "[FAIL] $err" -ForegroundColor Red
}
exit 1
