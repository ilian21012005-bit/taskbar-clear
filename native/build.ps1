# Build TaskbarClear.dll + inject-once.exe (requires VS 2022 Build Tools C++ + Windows SDK)
$ErrorActionPreference = 'Stop'

function Find-VcVars64 {
    $paths = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles}\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    )
    foreach ($p in $paths) {
        if (Test-Path -LiteralPath $p) { return $p }
    }

    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($install) {
            $candidate = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path -LiteralPath $candidate) { return $candidate }
        }
    }

    return $null
}

$vcvars = Find-VcVars64
$inDevShell = [bool]$env:VCToolsInstallDir -and [bool]$env:WindowsSdkDir
if (-not $vcvars -and -not $inDevShell) {
    throw 'vcvars64.bat introuvable. Installe VS 2022 Build Tools (C++ + Windows SDK).'
}

$root = Split-Path -Parent $PSScriptRoot
if ((Split-Path -Leaf $PSScriptRoot) -ne 'native') {
    $root = Split-Path -Parent $MyInvocation.MyCommand.Path
    $native = Join-Path $root 'native'
} else {
    $native = $PSScriptRoot
    $root = Split-Path -Parent $native
}

. (Join-Path $native 'build-config.ps1')

$src = Join-Path $native 'TaskbarClear'
$inj = Join-Path $native 'inject-once'
$out = Join-Path $root 'bin'
$obj = Join-Path $native 'obj'
New-Item -ItemType Directory -Force -Path $out, $obj | Out-Null
Get-ChildItem -LiteralPath $obj -Filter 'TaskbarClear.locked.*.dll' -ErrorAction SilentlyContinue | ForEach-Object {
    Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue
}

$vcvarsLine = if ($vcvars) { "call `"$vcvars`"`r`nif errorlevel 1 exit /b 1" } else { "rem MSVC deja dans PATH (Developer Shell)" }
$clDll = Format-TaskbarClearClCommand -SrcDir $src -OutDll "$out\TaskbarClear_new.dll" -ObjFile "$obj\TaskbarClear.obj"
$clExe = Format-InjectOnceClCommand -InjDir $inj -OutExe "$out\inject-once_new.exe" -ObjFile "$obj\inject-once.obj"

$tmp = Join-Path $obj 'build-taskbarclear.cmd'
@"
@echo off
$vcvarsLine
$clDll
if errorlevel 1 exit /b 1
$clExe
if errorlevel 1 exit /b 1
move /y "$out\inject-once_new.exe" "$out\inject-once.exe" >nul
if errorlevel 1 exit /b 1
echo BUILD_OK
"@ | Set-Content -Path $tmp -Encoding ASCII

try {
    cmd /c $tmp
    if ($LASTEXITCODE -ne 0) { throw "Build failed: $LASTEXITCODE" }
}
finally {
    if (Test-Path -LiteralPath $tmp) {
        Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    }
}

$dllFinal = Join-Path $out 'TaskbarClear.dll'
$dllNew = Join-Path $out 'TaskbarClear_new.dll'
if (Test-Path -LiteralPath $dllFinal) {
    $deleted = $false
    try {
        Remove-Item -LiteralPath $dllFinal -Force -ErrorAction Stop
        $deleted = $true
    }
    catch {
        $deleted = $false
    }
    if (-not $deleted) {
        $lockedBackup = Join-Path $obj ("TaskbarClear.locked.{0}.dll" -f ([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()))
        try {
            Move-Item -LiteralPath $dllFinal -Destination $lockedBackup -Force -ErrorAction Stop
            $deleted = $true
        }
        catch {
            Write-Warning "TaskbarClear.dll verrouillee ($($_.Exception.Message)) - binaire dans TaskbarClear_new.dll"
        }
    }
    if ($deleted) {
        Move-Item -LiteralPath $dllNew -Destination $dllFinal -Force
    }
}
else {
    Move-Item -LiteralPath $dllNew -Destination $dllFinal -Force
}
Get-Item "$out\TaskbarClear.dll", "$out\inject-once.exe" | Format-Table Name, Length, LastWriteTime
