#Requires -Version 5.1
[CmdletBinding()]
param(
    [switch]$RequireNativeBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. (Join-Path $root 'scripts\lib.ps1')
. (Join-Path $root 'visual-clean\visual-clean-core.ps1')
. (Join-Path $root 'native\build-config.ps1')

$mustCompile = $RequireNativeBuild -or ($env:GITHUB_ACTIONS -eq 'true')
$rng = New-Object System.Random 20261213

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw "Assertion failed: $Message" }
}

Write-Host '=== Property 1: PowerShell 5.1 AST parse + negative mutation ==='
$psFiles = @(Get-ChildItem -LiteralPath $root -Recurse -Filter *.ps1 | Where-Object {
    $_.FullName -notmatch '\\\.git\\' -and $_.FullName -notmatch '\\archive\\' -and $_.FullName -notmatch '\\native\\obj\\'
})
Assert-True ($psFiles.Count -ge 10) 'Expected at least 10 ps1 files'
foreach ($f in $psFiles) {
    $tokens = $null; $errors = $null
    $null = [Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$tokens, [ref]$errors)
    Assert-True ($null -eq $errors -or $errors.Count -eq 0) "Syntax error in $($f.FullName)"
}
$negErrors = $null; $negTokens = $null
$null = [Management.Automation.Language.Parser]::ParseInput('function Bad { if ($true) { }', [ref]$negTokens, [ref]$negErrors)
Assert-True ($negErrors.Count -gt 0) 'Parser must reject broken syntax'

Write-Host '=== Property 2: Test-SubPath sibling prefix & traversal (200 cases) ==='
$alphabet = 'abcdefghijklmnopqrstuvwxyz0123456789_-'
for ($i = 0; $i -lt 200; $i++) {
    $seg = -join (1..6 | ForEach-Object { $alphabet[$rng.Next($alphabet.Length)] })
    $parent = "C:\base\$seg\bin"
    Assert-True (Test-SubPath -ChildPath "$parent\inject-once.exe" -ParentDir $parent) "Valid child rejected: $parent"
    Assert-True (Test-SubPath -ChildPath "$parent\sub\..\inject-once.exe" -ParentDir $parent) 'Normalized child rejected'
    Assert-True (-not (Test-SubPath -ChildPath "C:\base\$seg\bin-evil\inject-once.exe" -ParentDir $parent)) 'Sibling prefix bypass!'
    Assert-True (-not (Test-SubPath -ChildPath "$parent\..\bin-evil\inject-once.exe" -ParentDir $parent)) 'Traversal bypass!'
    Assert-True (-not (Test-SubPath -ChildPath "D:\base\$seg\bin\inject-once.exe" -ParentDir $parent)) 'Cross-drive bypass!'
}
Assert-True (Test-SubPath -ChildPath 'C:\base\bin' -ParentDir 'C:\base\bin\') 'Exact directory match with trailing slash must pass'
Assert-True (Test-SubPath -ChildPath 'c:\BASE\BIN\inject-once.exe' -ParentDir 'C:\base\bin') 'Case-insensitive child match must pass'
Assert-True (-not (Test-SubPath -ChildPath '' -ParentDir 'C:\base\bin')) 'Empty child path must fail'
Assert-True (-not (Test-SubPath -ChildPath 'C:\base\bin\a.exe' -ParentDir '   ')) 'Whitespace parent path must fail'

Write-Host '=== Property 3: Format-UnlockTaskXml escaping & round-trip (200 cases) ==='
$specials = @('a', 'b', ' ', '&', '<', '>', '"', "'", 'é', '\', '_', '-')
for ($i = 0; $i -lt 200; $i++) {
    $tok = -join (1..12 | ForEach-Object { $specials[$rng.Next($specials.Count)] })
    $desc = "Desc $tok"
    $user = "DOM$tok\user$tok"
    $cmd  = "C:\Dir $tok\bin\inject-once.exe"
    $args = "--logon --tag `"$tok`""
    $dir  = "C:\Dir $tok\bin"
    $xmlText = Format-UnlockTaskXml -Description $desc -UserId $user -Command $cmd -Arguments $args -WorkingDirectory $dir -Delay 'PT5S'
    $doc = [xml]$xmlText
    Assert-True ($doc.Task.RegistrationInfo.Description -eq $desc) 'Description mismatch'
    Assert-True ($doc.Task.Triggers.SessionStateChangeTrigger.StateChange -eq 'SessionUnlock') 'StateChange mismatch'
    Assert-True ($doc.Task.Triggers.SessionStateChangeTrigger.Delay -eq 'PT5S') 'Delay mismatch'
    Assert-True ($doc.Task.Principals.Principal.RunLevel -eq 'LeastPrivilege') 'RunLevel must be LeastPrivilege'
    Assert-True ($doc.Task.Principals.Principal.LogonType -eq 'InteractiveToken') 'LogonType mismatch'
    Assert-True ($doc.Task.Principals.Principal.UserId -eq $user) 'UserId mismatch'
    Assert-True ($doc.Task.Actions.Exec.Command -eq $cmd) 'Command mismatch'
    Assert-True ($doc.Task.Actions.Exec.Arguments -eq $args) 'Arguments mismatch'
    Assert-True ($doc.Task.Actions.Exec.WorkingDirectory -eq $dir) 'WorkingDirectory mismatch'
    Assert-True ($doc.Task.Settings.DisallowStartIfOnBatteries -eq 'false') 'DisallowStartIfOnBatteries must be false'
    Assert-True ($doc.Task.Settings.StopIfGoingOnBatteries -eq 'false') 'StopIfGoingOnBatteries must be false'
}
$xmlInjPayload = '</Arguments><Exec><Command>evil.exe</Command></Exec><Arguments>'
$xmlInjDoc = [xml](Format-UnlockTaskXml -Description 'd' -UserId 'u' -Command 'C:\bin\inject-once.exe' -Arguments $xmlInjPayload -WorkingDirectory 'C:\bin' -Delay 'PT5S')
Assert-True (@($xmlInjDoc.Task.Actions.Exec).Count -eq 1) 'XML injection created extra Exec element'
Assert-True ($xmlInjDoc.Task.Actions.Exec.Arguments -eq $xmlInjPayload) 'XML injection payload was not preserved verbatim'

Write-Host '=== Property 4: Test-ScheduledTaskResultOk (200 cases) ==='
Assert-True (Test-ScheduledTaskResultOk -LastTaskResult 0) '0 must be OK'
Assert-True (Test-ScheduledTaskResultOk -LastTaskResult 267011) '267011 must be OK'
Assert-True (-not (Test-ScheduledTaskResultOk -LastTaskResult -1)) '-1 must fail'
Assert-True (-not (Test-ScheduledTaskResultOk -LastTaskResult -2147024894)) 'negative HRESULT must fail'
for ($i = 0; $i -lt 200; $i++) {
    $code = $rng.Next(1, 1000000)
    if ($code -eq 267011) { $code = 267012 }
    Assert-True (-not (Test-ScheduledTaskResultOk -LastTaskResult $code)) "Code $code should fail"
}

Write-Host '=== Property 5: Test-ChecksumManifest anti-vacuous checks ==='
$tmpDir = Join-Path ([IO.Path]::GetTempPath()) ("ttb-prop-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null
try {
    $f1 = Join-Path $tmpDir 'inject-once.exe'
    $f2 = Join-Path $tmpDir 'TaskbarClear.dll'
    [IO.File]::WriteAllBytes($f1, [byte[]](1, 2, 3, 4))
    [IO.File]::WriteAllBytes($f2, [byte[]](5, 6, 7, 8))
    $h1 = (Get-FileHash -LiteralPath $f1 -Algorithm SHA256).Hash.ToLowerInvariant()
    $h2 = (Get-FileHash -LiteralPath $f2 -Algorithm SHA256).Hash.ToLowerInvariant()
    $manifest = Join-Path $tmpDir 'CHECKSUMS.sha256'

    @("$h1  inject-once.exe", "$h2  TaskbarClear.dll") | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok 'Valid manifest must pass'

    @('') | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Empty manifest must fail'

    @('# comment only') | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Comment-only manifest must fail'

    @("$h1  inject-once.exe") | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Missing TaskbarClear.dll must fail'

    @('badline') | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Malformed line must fail'

    @("$h1  inject-once.exe", ("0" * 64 + "  TaskbarClear.dll")) | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Mismatch hash must fail'

    @("$h1  inject-once.exe", "$h1  inject-once.exe", "$h2  TaskbarClear.dll") | Set-Content -LiteralPath $manifest -Encoding ASCII
    Assert-True (-not (Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir).Ok) 'Duplicate entry must fail'

    Assert-True (-not (Test-ChecksumManifest -ManifestPath (Join-Path $tmpDir 'does-not-exist.sha256') -BinDir $tmpDir).Ok) 'Missing manifest file must fail'

    foreach ($badEntry in @('..\inject-once.exe', 'sub\inject-once.exe', 'sub/TaskbarClear.dll')) {
        @("$h1  $badEntry", "$h2  TaskbarClear.dll") | Set-Content -LiteralPath $manifest -Encoding ASCII
        $badRes = Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir
        Assert-True (-not $badRes.Ok) "Traversal/path entry must fail: $badEntry"
    }

    foreach ($badHashLine in @(
        (('a' * 63) + '  inject-once.exe'),
        (('a' * 65) + '  inject-once.exe'),
        (('g' * 64) + '  inject-once.exe'),
        ("${h1}inject-once.exe")
    )) {
        @($badHashLine, "$h2  TaskbarClear.dll") | Set-Content -LiteralPath $manifest -Encoding ASCII
        $badHashRes = Test-ChecksumManifest -ManifestPath $manifest -BinDir $tmpDir
        Assert-True (-not $badHashRes.Ok) "Malformed hash line must fail: $badHashLine"
    }

    # End-to-end negative tests on an isolated copy of scripts\verify-checksums.ps1
    $vcRoot = Join-Path $tmpDir 'vc-e2e'
    $vcScripts = Join-Path $vcRoot 'scripts'
    $vcBin = Join-Path $vcRoot 'bin'
    New-Item -ItemType Directory -Path $vcScripts, $vcBin -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $root 'scripts\lib.ps1') -Destination (Join-Path $vcScripts 'lib.ps1') -Force
    Copy-Item -LiteralPath (Join-Path $root 'scripts\verify-checksums.ps1') -Destination (Join-Path $vcScripts 'verify-checksums.ps1') -Force
    $vcExe = Join-Path $vcBin 'inject-once.exe'
    $vcDll = Join-Path $vcBin 'TaskbarClear.dll'
    $vcManifest = Join-Path $vcBin 'CHECKSUMS.sha256'
    $vcScript = Join-Path $vcScripts 'verify-checksums.ps1'
    $psHost = (Get-Process -Id $PID).Path

    [IO.File]::WriteAllBytes($vcExe, [byte[]](10, 20, 30, 40))
    [IO.File]::WriteAllBytes($vcDll, [byte[]](50, 60, 70, 80))
    $vcH1 = (Get-FileHash -LiteralPath $vcExe -Algorithm SHA256).Hash.ToLowerInvariant()
    $vcH2 = (Get-FileHash -LiteralPath $vcDll -Algorithm SHA256).Hash.ToLowerInvariant()
    @("$vcH1  inject-once.exe", "$vcH2  TaskbarClear.dll") | Set-Content -LiteralPath $vcManifest -Encoding ASCII
    & $psHost -NoProfile -File $vcScript | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "verify-checksums.ps1 must return 0 for valid binaries (got $LASTEXITCODE)"

    # Altered file on disk -> exit 1
    [IO.File]::WriteAllBytes($vcExe, [byte[]](10, 20, 30, 41))
    & $psHost -NoProfile -File $vcScript | Out-Null
    Assert-True ($LASTEXITCODE -ne 0) 'verify-checksums.ps1 must fail on altered file'

    # Missing file on disk -> exit 1
    [IO.File]::WriteAllBytes($vcExe, [byte[]](10, 20, 30, 40))
    Remove-Item -LiteralPath $vcDll -Force
    & $psHost -NoProfile -File $vcScript | Out-Null
    Assert-True ($LASTEXITCODE -ne 0) 'verify-checksums.ps1 must fail on missing file'

    # Malformed hash -> exit 1
    [IO.File]::WriteAllBytes($vcDll, [byte[]](50, 60, 70, 80))
    @('not-a-sha256  inject-once.exe', "$vcH2  TaskbarClear.dll") | Set-Content -LiteralPath $vcManifest -Encoding ASCII
    & $psHost -NoProfile -File $vcScript | Out-Null
    Assert-True ($LASTEXITCODE -ne 0) 'verify-checksums.ps1 must fail on malformed hash'

    Write-Host '=== Property 6: visual-clean lossless Apply->Apply->Restore (100 cases) ==='
    $specs = Get-VisualCleanRegistrySpec
    for ($trial = 0; $trial -lt 100; $trial++) {
        $store = @{}
        $initial = @{}
        foreach ($spec in $specs) {
            $present = ($rng.Next(4) -ne 0)
            if ($present) {
                $val = switch ($spec.Type) {
                    'DWord'  { $rng.Next(0, 5) }
                    'String' { [string]$rng.Next(0, 500) }
                    'Binary' {
                        $b = New-Object byte[] 8
                        $rng.NextBytes($b)
                        $b
                    }
                }
                $key = "$($spec.Path)|$($spec.Name)"
                $store[$key] = $val
                $initial[$key] = if ($val -is [byte[]]) { [byte[]]$val.Clone() } else { $val }
            }
        }

        $refreshHistory = New-Object System.Collections.Generic.List[bool]
        $ops = @{
            Read = {
                param([string]$p, [string]$n)
                $k = "$p|$n"
                if ($store.ContainsKey($k)) { return ,$store[$k] }
                return $null
            }
            Write = {
                param([string]$p, [string]$n, $v, [string]$t)
                $store["$p|$n"] = if ($v -is [byte[]]) { [byte[]]$v.Clone() } else { $v }
            }
            Remove = {
                param([string]$p, [string]$n)
                $null = $store.Remove("$p|$n")
            }
            Refresh = {
                param([bool]$en)
                $refreshHistory.Add($en)
            }
        }

        $backupFile = Join-Path $tmpDir "vc-backup-$trial.json"
        $r1 = Invoke-VisualCleanApply -BackupPath $backupFile -RegOps $ops
        Assert-True $r1.BackupWritten 'First apply must write backup'
        $backupSnapshot = Get-Content -LiteralPath $backupFile -Raw -Encoding UTF8

        # Second apply must preserve original backup
        $r2 = Invoke-VisualCleanApply -BackupPath $backupFile -RegOps $ops
        Assert-True (-not $r2.BackupWritten) 'Second apply must NOT overwrite backup'
        $backupAfter = Get-Content -LiteralPath $backupFile -Raw -Encoding UTF8
        Assert-True ($backupSnapshot -eq $backupAfter) 'Backup modified by second apply'
        Assert-True ($refreshHistory[0] -eq $false -and $refreshHistory[1] -eq $false) 'Apply must pass EnableEffects=false'

        # OnlyIfChanged when already applied: 0 writes, 0 Refresh calls
        $r3 = Invoke-VisualCleanApply -BackupPath $backupFile -SkipBackup -OnlyIfChanged -RegOps $ops
        Assert-True ($r3.ChangedCount -eq 0) "OnlyIfChanged should skip all writes when unchanged (got $($r3.ChangedCount))"
        Assert-True (-not $r3.Refreshed) 'OnlyIfChanged should not refresh when unchanged'
        Assert-True ($refreshHistory.Count -eq 2) 'OnlyIfChanged must not call Refresh when unchanged'

        # Drift on a single key -> OnlyIfChanged updates only that key and refreshes
        $store['HKCU:\Control Panel\Desktop|MenuShowDelay'] = '400'
        $r4 = Invoke-VisualCleanApply -BackupPath $backupFile -SkipBackup -OnlyIfChanged -RegOps $ops
        Assert-True ($r4.ChangedCount -eq 1) "OnlyIfChanged should update exactly 1 drifted key (got $($r4.ChangedCount))"
        Assert-True ($r4.Refreshed) 'OnlyIfChanged must refresh when a key changed'
        Assert-True ($refreshHistory.Count -eq 3 -and $refreshHistory[2] -eq $false) 'Refresh must be called with EnableEffects=false on drift'

        # Restore must produce exact initial state
        $null = Invoke-VisualCleanRestore -BackupPath $backupFile -RegOps $ops
        Assert-True ($refreshHistory[3] -eq $true) 'Restore must pass EnableEffects=true'
        Assert-True ($store.Count -eq $initial.Count) "Key count mismatch after restore: $($store.Count) vs $($initial.Count)"
        foreach ($k in $initial.Keys) {
            Assert-True ($store.ContainsKey($k)) "Missing restored key: $k"
            $exp = $initial[$k]
            $act = $store[$k]
            if ($exp -is [byte[]]) {
                Assert-True (([Convert]::ToBase64String($exp)) -eq ([Convert]::ToBase64String($act))) "Binary mismatch for $k"
            }
            else {
                Assert-True ("$exp" -eq "$act") "Value mismatch for $k ($exp vs $act)"
            }
        }
    }

    # Tampered backup with valid entry followed by disallowed entry must reject with ZERO writes (two-pass atomic check)
    $tamperedBackup = Join-Path $tmpDir 'vc-tampered.json'
    @{
        SavedAt = (Get-Date).ToString('o')
        Values  = @(
            @{
                Path   = 'HKCU:\Control Panel\Desktop'
                Name   = 'MenuShowDelay'
                Type   = 'String'
                Exists = $true
                Value  = '400'
            },
            @{
                Path   = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
                Name   = 'Evil'
                Type   = 'String'
                Exists = $true
                Value  = 'calc.exe'
            }
        )
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $tamperedBackup -Encoding UTF8
    $tamperedRejected = $false
    $tamperedWrites = 0
    try {
        $null = Invoke-VisualCleanRestore -BackupPath $tamperedBackup -RegOps @{
            Read    = { $null }
            Write   = { $script:tamperedWrites++ }
            Remove  = { $script:tamperedWrites++ }
            Refresh = { }
        }
    }
    catch {
        $tamperedRejected = $true
    }
    Assert-True $tamperedRejected 'Invoke-VisualCleanRestore must reject disallowed registry keys'
    Assert-True ($tamperedWrites -eq 0) 'Invoke-VisualCleanRestore must not perform writes on disallowed keys'

    # Registry allowlist spec invariants (HKCU only, valid types, unique Path|Name)
    $seenSpecs = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($spec in $specs) {
        Assert-True ($spec.Path.StartsWith('HKCU:\', [StringComparison]::OrdinalIgnoreCase)) "Spec must target HKCU only: $($spec.Path)"
        Assert-True (-not [string]::IsNullOrWhiteSpace($spec.Name)) "Spec name must be non-empty: $($spec.Path)"
        Assert-True ($spec.Type -in @('String', 'DWord', 'Binary')) "Unsupported spec type: $($spec.Type)"
        Assert-True ($seenSpecs.Add("$($spec.Path)|$($spec.Name)")) "Duplicate registry spec: $($spec.Path)|$($spec.Name)"
    }

    function Assert-RestoreRejected {
        param([string]$Label, [object[]]$Values)
        $badPath = Join-Path $tmpDir ('vc-bad-' + [guid]::NewGuid().ToString('N') + '.json')
        @{ SavedAt = (Get-Date).ToString('o'); Values = $Values } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $badPath -Encoding UTF8
        $rejected = $false
        $script:rejectWrites = 0
        try {
            $null = Invoke-VisualCleanRestore -BackupPath $badPath -RegOps @{
                Read    = { $null }
                Write   = { $script:rejectWrites++ }
                Remove  = { $script:rejectWrites++ }
                Refresh = { }
            }
        }
        catch {
            $rejected = $true
        }
        Assert-True $rejected "Invoke-VisualCleanRestore must reject: $Label"
        Assert-True ($script:rejectWrites -eq 0) "Invoke-VisualCleanRestore must perform 0 writes on: $Label"
    }

    $validFirst = @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'MenuShowDelay'; Type = 'String'; Exists = $true; Value = '400' }
    Assert-RestoreRejected -Label 'disallowed name under allowed path' -Values @($validFirst, @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'Wallpaper'; Type = 'String'; Exists = $true; Value = 'x' })
    Assert-RestoreRejected -Label 'type mismatch on allowed key' -Values @($validFirst, @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'DragFullWindows'; Type = 'DWord'; Exists = $true; Value = 0 })
    Assert-RestoreRejected -Label 'invalid Base64 Binary value' -Values @($validFirst, @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'UserPreferencesMask'; Type = 'Binary'; Exists = $true; Value = '!!!not-base64!!!' })
    Assert-RestoreRejected -Label 'invalid DWord value' -Values @($validFirst, @{ Path = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; Name = 'TaskbarAnimations'; Type = 'DWord'; Exists = $true; Value = 'not-an-int' })
    Assert-RestoreRejected -Label 'quoting/injection in path' -Values @($validFirst, @{ Path = "HKCU:\Control Panel\Desktop'; calc.exe"; Name = 'MenuShowDelay'; Type = 'String'; Exists = $true; Value = '0' })
    Assert-RestoreRejected -Label 'quoting/injection in name' -Values @($validFirst, @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'MenuShowDelay";evil'; Type = 'String'; Exists = $true; Value = '0' })

    $missingBackupRejected = $false
    try {
        $null = Invoke-VisualCleanRestore -BackupPath (Join-Path $tmpDir 'vc-missing.json') -RegOps @{
            Read = { $null }; Write = { }; Remove = { }; Refresh = { }
        }
    }
    catch {
        $missingBackupRejected = $true
    }
    Assert-True $missingBackupRejected 'Invoke-VisualCleanRestore must fail when backup file is missing'

    # Legacy backup without Exists property (non-null -> Write, null -> Remove)
    $legacyBackup = Join-Path $tmpDir 'vc-legacy.json'
    @{
        SavedAt = (Get-Date).ToString('o')
        Values  = @(
            @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'MenuShowDelay'; Type = 'String'; Value = '250' },
            @{ Path = 'HKCU:\Control Panel\Desktop'; Name = 'DragFullWindows'; Type = 'String'; Value = $null }
        )
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $legacyBackup -Encoding UTF8
    $legacyStore = @{ 'HKCU:\Control Panel\Desktop|DragFullWindows' = '0' }
    $legacyRes = Invoke-VisualCleanRestore -BackupPath $legacyBackup -RegOps @{
        Read    = { param([string]$p, [string]$n) $legacyStore["$p|$n"] }
        Write   = { param([string]$p, [string]$n, $v, [string]$t) $legacyStore["$p|$n"] = $v }
        Remove  = { param([string]$p, [string]$n) $null = $legacyStore.Remove("$p|$n") }
        Refresh = { }
    }
    Assert-True ($legacyRes.Restored -eq 1 -and $legacyRes.Removed -eq 1) 'Legacy backup Exists fallback mismatch'
    Assert-True ($legacyStore['HKCU:\Control Panel\Desktop|MenuShowDelay'] -eq '250') 'Legacy restore failed to write value'
    Assert-True (-not $legacyStore.ContainsKey('HKCU:\Control Panel\Desktop|DragFullWindows')) 'Legacy restore failed to remove null entry'

    Write-Host '=== Property 7: Invoke-WithRetry & Rotate-LogFile (100 cases) ==='
    for ($trial = 0; $trial -lt 100; $trial++) {
        $maxAtt = $rng.Next(1, 6)
        $delaySec = $rng.Next(0, 10)
        $seq = @(1..$maxAtt | ForEach-Object { if ($rng.Next(3) -eq 0) { 0 } else { $rng.Next(1, 9) } })
        $firstZero = [Array]::IndexOf($seq, 0)
        $script:calls = 0
        $script:sleeps = 0
        $rc = Invoke-WithRetry -MaxAttempts $maxAtt -RetryDelaySeconds $delaySec -Action {
            param([int]$a)
            $script:calls++
            return $seq[$a - 1]
        } -SleepFn {
            param([int]$s)
            Assert-True ($s -eq $delaySec) 'Unexpected sleep duration'
            $script:sleeps++
        }
        $expCalls = if ($firstZero -ge 0) { $firstZero + 1 } else { $maxAtt }
        $expRc = if ($firstZero -ge 0) { 0 } else { $seq[$maxAtt - 1] }
        Assert-True ($script:calls -eq $expCalls) "Retry call count mismatch"
        Assert-True ($script:sleeps -eq ($expCalls - 1)) "Retry sleep count mismatch"
        Assert-True ($rc -eq $expRc) "Retry return code mismatch"
    }

    $script:clampCalls = 0
    $script:clampDelay = -1
    $clampRc = Invoke-WithRetry -MaxAttempts 0 -RetryDelaySeconds -5 -Action {
        $script:clampCalls++
        return 4
    } -SleepFn {
        param([int]$s)
        $script:clampDelay = $s
    }
    Assert-True ($script:clampCalls -eq 1 -and $clampRc -eq 4 -and $script:clampDelay -eq -1) 'MaxAttempts=0 must clamp to 1'

    $script:negSleep = -1
    $null = Invoke-WithRetry -MaxAttempts 2 -RetryDelaySeconds -5 -Action {
        param([int]$a)
        if ($a -eq 1) { return 2 }
        return 0
    } -SleepFn {
        param([int]$s)
        $script:negSleep = $s
    }
    Assert-True ($script:negSleep -eq 0) 'Negative RetryDelaySeconds must clamp to 0'

    $rotLog = Join-Path $tmpDir 'rot.log'
    Rotate-LogFile -Path (Join-Path $tmpDir 'missing.log') -MaxBytes 128 -KeepLines 5
    'short' | Set-Content -LiteralPath $rotLog -Encoding UTF8
    Rotate-LogFile -Path $rotLog -MaxBytes 4096 -KeepLines 10
    Assert-True ((@(Get-Content -LiteralPath $rotLog)).Count -eq 1) 'Small log file must not be truncated'

    1..300 | ForEach-Object { "line-$($_)-" + ('x' * 300) } | Set-Content -LiteralPath $rotLog -Encoding UTF8
    Rotate-LogFile -Path $rotLog -MaxBytes 4096 -KeepLines 10
    $kept = @(Get-Content -LiteralPath $rotLog)
    Assert-True ($kept.Count -eq 10) "Expected 10 rotated lines, got $($kept.Count)"
    Assert-True ($kept[9] -like 'line-300-*') 'Newest line lost in log rotation'

    Rotate-LogFile -Path $rotLog -MaxBytes 16 -KeepLines 0
    Assert-True ((@(Get-Content -LiteralPath $rotLog)).Count -eq 0) 'KeepLines=0 must empty oversized log'
}
finally {
    if (Test-Path -LiteralPath $tmpDir) {
        Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host '=== Property 8: cl.exe flag ordering (/Fe and /Fo before /link) & GUI subsystem ==='
Assert-True (-not (Test-Path -LiteralPath (Join-Path $root 'native\build.cmd'))) 'build.cmd should be removed'
foreach ($scriptPath in @((Join-Path $root 'native\build.ps1'), (Join-Path $root '.github\workflows\build.yml'))) {
    $text = Get-Content -LiteralPath $scriptPath -Raw
    Assert-True ($text -match 'build-config\.ps1') "build-config.ps1 must be sourced in $scriptPath"
}
$sampleDllCmd = Format-TaskbarClearClCommand -SrcDir 'C:\src' -OutDll 'C:\out\TaskbarClear.dll' -ObjFile 'C:\obj\TaskbarClear.obj'
$sampleExeCmd = Format-InjectOnceClCommand -InjDir 'C:\inj' -OutExe 'C:\out\inject-once.exe' -ObjFile 'C:\obj\inject-once.obj'
foreach ($cmdLine in @($sampleDllCmd, $sampleExeCmd)) {
    Assert-True ($cmdLine.IndexOf('/Fe:') -lt $cmdLine.IndexOf('/link')) "/Fe: after /link in $cmdLine"
    Assert-True ($cmdLine.IndexOf('/Fo:') -lt $cmdLine.IndexOf('/link')) "/Fo: after /link in $cmdLine"
    foreach ($reqFlag in @('/MT', '/GUARD:CF', '/CETCOMPAT', '/Brepro', '/NODEFAULTLIB:libucrt.lib', '/DEFAULTLIB:ucrt.lib')) {
        Assert-True ($cmdLine -match [regex]::Escape($reqFlag)) "Missing required flag $reqFlag in $cmdLine"
    }
}
Assert-True ($sampleExeCmd -match '/SUBSYSTEM:WINDOWS\s+/ENTRY:wmainCRTStartup') 'inject-once.exe must link with /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup'

Write-Host '=== Property 9: Static C++ invariants ==='
$defText = Get-Content -LiteralPath (Join-Path $root 'native\TaskbarClear\TaskbarClear.def') -Raw
Assert-True ($defText -notmatch 'SetTaskbar|GetTaskbarTAPVersion') 'Dead IPC exports still in TaskbarClear.def'
Assert-True ($defText -match 'TaskbarClearRetry') 'TaskbarClearRetry export missing in TaskbarClear.def'
$cppText = Get-Content -LiteralPath (Join-Path $root 'native\TaskbarClear\TaskbarClear.cpp') -Raw
Assert-True ($cppText -notmatch 'WH_CALLWNDPROC|SetWindowsHookEx') 'Broken WH_CALLWNDPROC hook still present'
Assert-True ($cppText -match 'E_POINTER' -and $cppText -match 'SRWLOCK') 'Missing COM safety checks'
Assert-True ($cppText -match 'CoInitializeEx' -and $cppText -match 'UnadviseVisualTreeChange' -and $cppText -match 'CloseTapReadyEvent') 'Missing COM thread init, unadvise, or tap-ready cleanup'
$injText = Get-Content -LiteralPath (Join-Path $root 'native\inject-once\inject-once.cpp') -Raw
Assert-True ($injText -notmatch 'HMODULE modules\[512\]') 'Fixed stack modules[512] still present'
Assert-True ($injText -match 'WAIT_OBJECT_0' -and $injText -match 'GetFinalPathNameByHandleW') 'Missing inject-once safety guards'
Assert-True ($injText -match 'AttachConsole\(ATTACH_PARENT_PROCESS\)') 'inject-once.cpp must attach parent console in interactive mode'
Assert-True ($injText -match 'IsWow64Process2' -and $injText -match 'IsCompatibleTargetArchitecture') 'inject-once.cpp must guard target architecture via IsWow64Process2'
Assert-True ($injText -match 'QueryFullProcessImageNameW' -and $injText -match 'IsTrustedExplorerImagePath') 'inject-once.cpp must verify target process is %SystemRoot%\explorer.exe'
Assert-True ($injText -match 'FILE_FLAG_OPEN_REPARSE_POINT' -and $injText -match 'GetFileInformationByHandle' -and $injText -match 'SetEndOfFile') 'inject-once.cpp must open logs with FILE_FLAG_OPEN_REPARSE_POINT, verify handle attributes, and truncate via SetEndOfFile'
Assert-True ($injText -match 'GetProcessTimes' -and $injText -match 'IsSameProcessCreationTime') 'inject-once.cpp must verify identical process creation time before TriggerRemoteRetry'
Assert-True ($injText -match 'canonicalImage\.empty\(\)\s*\|\|\s*canonicalWinDir\.empty\(\)') 'inject-once.cpp must fail closed when canonicalization fails'
Assert-True ($injText -match 'ClampRetryAttempts') 'inject-once.cpp must clamp CLI retry args'
Assert-True ($cppText -match '!\s*workerWux') 'TaskbarClear.cpp must not spawn IxdeWorkerProc without holding workerWux ref'
$setupText = Get-Content -LiteralPath (Join-Path $root 'setup.ps1') -Raw
Assert-True ($setupText -match 'PROCESSOR_ARCHITEW6432' -and $setupText -match 'AMD64') 'setup.ps1 must verify x64 (AMD64) architecture'
$binExeBytes = [IO.File]::ReadAllBytes((Join-Path $root 'bin\inject-once.exe'))
$binPeOffset = [BitConverter]::ToInt32($binExeBytes, 0x3C)
$binSubsystem = [BitConverter]::ToUInt16($binExeBytes, $binPeOffset + 24 + 68)
Assert-True ($binSubsystem -eq 2) "bin\inject-once.exe must use WINDOWS_GUI subsystem (2), got $binSubsystem"
foreach ($hdrRel in @('native\TaskbarClear\TaskbarClear.h', 'native\TaskbarClear\TaskbarClearCore.h')) {
    $hdrText = Get-Content -LiteralPath (Join-Path $root $hdrRel) -Raw
    Assert-True ($hdrText -match '(?m)^#ifndef WIN32_LEAN_AND_MEAN\r?\n#define WIN32_LEAN_AND_MEAN') "Unguarded WIN32_LEAN_AND_MEAN in $hdrRel"
}
$propCppText = Get-Content -LiteralPath (Join-Path $root 'tests\cpp\property_tests.cpp') -Raw
Assert-True ($propCppText -notmatch '(?m)\bel\.(Name|Type)\s*=\s*L"') 'Raw wide literal assigned to BSTR field in property_tests.cpp'
$installTaskText = Get-Content -LiteralPath (Join-Path $root 'install-task.ps1') -Raw
Assert-True (([regex]::Matches($installTaskText, 'Register-ScheduledTask[\s\S]*?-Force')).Count -ge 2) 'install-task.ps1 must pass -Force to Register-ScheduledTask'
$visualInstallText = Get-Content -LiteralPath (Join-Path $root 'visual-clean\install-visual-clean-task.ps1') -Raw
Assert-True ($visualInstallText -match 'Register-ScheduledTask[\s\S]*?-Force') 'visual-clean/install-visual-clean-task.ps1 must pass -Force to Register-ScheduledTask'
$libText = Get-Content -LiteralPath (Join-Path $root 'scripts\lib.ps1') -Raw
Assert-True ($libText -match 'Impossible de supprimer la tache existante') 'Remove-ScheduledTaskSafe must report leftover elevated tasks instead of silently failing'
Assert-True ($libText -notmatch 'cmd\s+/c\s+"schtasks') 'scripts\lib.ps1 must invoke schtasks.exe directly without cmd /c'
$defExclText = Get-Content -LiteralPath (Join-Path $root 'add-defender-exclusion.ps1') -Raw
Assert-True ($defExclText -match 'inject-once\.exe' -and $defExclText -match 'TaskbarClear\.dll' -and $defExclText -match '-PassThru') 'add-defender-exclusion.ps1 must target binary files only and use -PassThru'
Assert-True ($defExclText -match 'quotedSelf') 'add-defender-exclusion.ps1 must quote script path under RunAs elevation'
Assert-True ($defExclText -notmatch 'Add-MpPreference\s+-ExclusionPath\s+\$binPath') 'add-defender-exclusion.ps1 must not exclude the entire bin directory'
$releaseYmlText = Get-Content -LiteralPath (Join-Path $root '.github\workflows\release.yml') -Raw
Assert-True ($releaseYmlText -match 'gh release upload[\s\S]*?--clobber' -and $releaseYmlText -notmatch '\$\{\{\s*env\.ZIP\s*\}\}') 'release.yml must be rerunnable and avoid direct ${{ env.ZIP }} interpolation in pwsh'
Assert-True ($releaseYmlText -match '(?m)^permissions:\r?\n  contents: read\r?\n\r?\njobs:') 'release.yml must keep global permissions scoped to contents: read'
Assert-True ($releaseYmlText -match '(?m)^      id-token: write\r?$' -and $releaseYmlText -match '(?m)^      attestations: write\r?$') 'release.yml must grant id-token: write and attestations: write on the release job'
Assert-True ($releaseYmlText -match 'uses:\s*actions/attest-build-provenance@[0-9a-f]{40}\b') 'release.yml must pin actions/attest-build-provenance to a 40-hex commit SHA'

Write-Host '=== Property 10: Native MSVC /W4 build + C++ property tests + dumpbin ==='
$vcvarsCandidates = @(
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
)
$vcvars = $vcvarsCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
$inDevShell = [bool]$env:VCToolsInstallDir -and [bool]$env:WindowsSdkDir

$hasSdk = $false
if ($inDevShell) {
    $hasSdk = $true
}
elseif ($vcvars) {
    $sdkProbe = cmd /v:on /c "call `"$vcvars`" >nul 2>&1 && echo !WindowsSdkDir!"
    if ($sdkProbe -and $sdkProbe.Trim() -ne '' -and $sdkProbe.Trim() -ne '!WindowsSdkDir!' -and (Test-Path -LiteralPath (Join-Path $sdkProbe.Trim() 'Include'))) {
        $hasSdk = $true
    }
}

if (-not $hasSdk) {
    if ($mustCompile) {
        throw 'Windows SDK Include/Lib missing while native build is required.'
    }
    Write-Host 'SKIP: Native MSVC compilation + dumpbin (Windows SDK Include/Lib not installed locally; enforced in CI)'
}
else {
    $testOut = Join-Path $root 'native\obj\test'
    New-Item -ItemType Directory -Force -Path $testOut | Out-Null
    $srcDir = Join-Path $root 'native\TaskbarClear'
    $injDir = Join-Path $root 'native\inject-once'
    $propCpp = Join-Path $root 'tests\cpp\property_tests.cpp'
    $vcvarsLine = if ($vcvars) { "call `"$vcvars`"`r`nif errorlevel 1 exit /b 1" } else { 'rem dev shell' }
    $clDllTest = Format-TaskbarClearClCommand -SrcDir $srcDir -OutDll "$testOut\TaskbarClear.test.dll" -ObjFile "$testOut\TaskbarClear.obj" -WarningsAsErrors
    $clExeTest = Format-InjectOnceClCommand -InjDir $injDir -OutExe "$testOut\inject-once.test.exe" -ObjFile "$testOut\inject-once.obj" -WarningsAsErrors
    $cmdPath = Join-Path $testOut 'run-native-tests.cmd'
@"
@echo off
$vcvarsLine
$clDllTest
if errorlevel 1 exit /b 1
$clExeTest
if errorlevel 1 exit /b 1
pushd "$testOut"
cl.exe /nologo /analyze:only /W4 /WX /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /DWIN32 /DNDEBUG /D_WINDOWS /D_USRDLL /I"$srcDir" "$srcDir\TaskbarClear.cpp"
if errorlevel 1 (popd & exit /b 1)
cl.exe /nologo /analyze:only /W4 /WX /EHsc /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /I"$injDir" "$injDir\inject-once.cpp"
if errorlevel 1 (popd & exit /b 1)
popd
cl.exe /nologo /EHsc /O2 /MD /W4 /WX /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /I"$srcDir" /I"$injDir" "$propCpp" /Fe:"$testOut\property_tests.exe" /Fo:"$testOut\property_tests.obj" /link /MACHINE:X64 ole32.lib oleaut32.lib uuid.lib user32.lib
if errorlevel 1 exit /b 1
"$testOut\property_tests.exe"
if errorlevel 1 exit /b 1
cl.exe /nologo /EHsc /Zi /Od /MD /fsanitize=address /W4 /WX /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /I"$srcDir" /I"$injDir" "$propCpp" /Fd:"$testOut\property_tests_asan.pdb" /Fe:"$testOut\property_tests_asan.exe" /Fo:"$testOut\property_tests_asan.obj" /link /MACHINE:X64 ole32.lib oleaut32.lib uuid.lib user32.lib
if errorlevel 1 exit /b 1
"$testOut\property_tests_asan.exe"
if errorlevel 1 exit /b 1
dumpbin /nologo /imports "$testOut\TaskbarClear.test.dll" > "$testOut\imports.txt"
if errorlevel 1 exit /b 1
dumpbin /nologo /imports "$testOut\inject-once.test.exe" > "$testOut\inject-imports.txt"
if errorlevel 1 exit /b 1
dumpbin /nologo /exports "$testOut\TaskbarClear.test.dll" > "$testOut\exports.txt"
if errorlevel 1 exit /b 1
dumpbin /nologo /headers "$testOut\TaskbarClear.test.dll" > "$testOut\dll-headers.txt"
if errorlevel 1 exit /b 1
dumpbin /nologo /headers "$testOut\inject-once.test.exe" > "$testOut\exe-headers.txt"
if errorlevel 1 exit /b 1
"@ | Set-Content -Path $cmdPath -Encoding ASCII

    cmd /c $cmdPath
    Assert-True ($LASTEXITCODE -eq 0) "Native test build/run failed ($LASTEXITCODE)"

    $imports = Get-Content -LiteralPath (Join-Path $testOut 'imports.txt') -Raw
    Assert-True ($imports -notmatch '_wfsopen|SHGetFolderPathW|CreateFileW|WriteFile') 'Release DLL must have zero log/disk I/O imports'
    Assert-True ($imports -notmatch 'VCRUNTIME140|MSVCP140|api-ms-win-crt-stdio') 'Release DLL must not import VCRUNTIME140, MSVCP140, or stdio CRT'
    $injectImports = Get-Content -LiteralPath (Join-Path $testOut 'inject-imports.txt') -Raw
    Assert-True ($injectImports -notmatch 'VCRUNTIME140|MSVCP140') 'inject-once.exe must not import VCRUNTIME140 or MSVCP140'
    $exports = Get-Content -LiteralPath (Join-Path $testOut 'exports.txt') -Raw
    Assert-True ($exports -match 'DllGetClassObject' -and $exports -match 'DllCanUnloadNow' -and $exports -match 'TaskbarClearRetry') 'Expected COM/retry exports missing'
    Assert-True ($exports -notmatch 'SetTaskbar|GetTaskbarTAPVersion') 'Dead IPC exports present in DLL'
    foreach ($hdrFile in @('dll-headers.txt', 'exe-headers.txt')) {
        $hdrContent = Get-Content -LiteralPath (Join-Path $testOut $hdrFile) -Raw
        Assert-True ($hdrContent -match 'High Entropy Virtual Addresses') "Missing HIGHENTROPYVA in $hdrFile"
        Assert-True ($hdrContent -match 'Dynamic base') "Missing DYNAMICBASE in $hdrFile"
        Assert-True ($hdrContent -match 'NX compatible') "Missing NXCOMPAT in $hdrFile"
        Assert-True ($hdrContent -match 'Guard') "Missing GUARD:CF in $hdrFile"
        Assert-True ($hdrContent -match 'CET') "Missing CETCOMPAT in $hdrFile"
    }
    foreach ($binFile in @('TaskbarClear.test.dll', 'inject-once.test.exe')) {
        $binAscii = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $testOut $binFile)))
        Assert-True ($binAscii -notmatch '[A-Za-z]:\\Users\\') "Local user path leak detected in $binFile"
    }
    $testExeBytes = [IO.File]::ReadAllBytes((Join-Path $testOut 'inject-once.test.exe'))
    $testPeOffset = [BitConverter]::ToInt32($testExeBytes, 0x3C)
    $testSubsystem = [BitConverter]::ToUInt16($testExeBytes, $testPeOffset + 24 + 68)
    Assert-True ($testSubsystem -eq 2) "inject-once.test.exe must use WINDOWS_GUI subsystem (2), got $testSubsystem"
}

Write-Host 'ALL POWERSHELL PROPERTY TESTS PASSED'
