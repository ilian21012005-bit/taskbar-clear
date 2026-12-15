$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
function Check([string]$name, [scriptblock]$run) {
    Write-Output "CHECK: $name"
    & $run
    if ($LASTEXITCODE -ne 0) { throw "$name failed ($LASTEXITCODE)" }
}
$files = @(Get-ChildItem -LiteralPath $root -Recurse -Filter *.ps1 | Where-Object {
    $_.FullName -notmatch '\\\.git\\' -and $_.FullName -notmatch '\\archive\\' -and $_.FullName -notmatch '\\native\\obj\\'
})
foreach ($file in $files) {
    $tokens = $null; $errors = $null
    $null = [Management.Automation.Language.Parser]::ParseFile($file.FullName, [ref]$tokens, [ref]$errors)
    if ($errors) { throw ($errors | Out-String) }
}
if (Get-Command actionlint -ErrorAction SilentlyContinue) {
    Check 'GitHub Actions lint' { & actionlint .github/workflows/build.yml .github/workflows/release.yml }
}
Check 'Release checksums' { & .\scripts\verify-checksums.ps1 }
Check 'Property tests' { & .\tests\ps\PropertyTests.ps1 }
Write-Output 'PowerShell syntax, checksums, and property tests passed.'
