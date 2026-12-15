#Requires -Version 5.1
Set-StrictMode -Version Latest

function Format-TaskbarClearClCommand {
    param(
        [Parameter(Mandatory)][string]$SrcDir,
        [Parameter(Mandatory)][string]$OutDll,
        [Parameter(Mandatory)][string]$ObjFile,
        [switch]$WarningsAsErrors
    )

    $wx = if ($WarningsAsErrors) { ' /WX' } else { '' }
    $objDir = Split-Path -Parent $ObjFile
    $implib = if ($objDir) { Join-Path $objDir 'TaskbarClear.lib' } else { 'TaskbarClear.lib' }
    return ('cl.exe /nologo /LD /O2 /MT /EHs-c- /D_HAS_EXCEPTIONS=0 /GS /guard:cf /Gy /Gw /GL /Brepro /W4{0} /D_CRT_SECURE_NO_WARNINGS /DWIN32 /DNDEBUG /D_WINDOWS /D_USRDLL /I"{1}" "{1}\TaskbarClear.cpp" /Fe:"{2}" /Fo:"{3}" /link /DEF:"{1}\TaskbarClear.def" /IMPLIB:"{4}" /DLL /MACHINE:X64 /LTCG /OPT:REF /OPT:ICF /GUARD:CF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /Brepro /DEBUG:NONE /NODEFAULTLIB:libucrt.lib /DEFAULTLIB:ucrt.lib ole32.lib oleaut32.lib uuid.lib user32.lib' -f $wx, $SrcDir, $OutDll, $ObjFile, $implib)
}

function Format-InjectOnceClCommand {
    param(
        [Parameter(Mandatory)][string]$InjDir,
        [Parameter(Mandatory)][string]$OutExe,
        [Parameter(Mandatory)][string]$ObjFile,
        [switch]$WarningsAsErrors
    )

    $wx = if ($WarningsAsErrors) { ' /WX' } else { '' }
    return ('cl.exe /nologo /EHsc /O2 /MT /GS /guard:cf /Gy /Gw /GL /Brepro /W4{0} /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /I"{1}" "{1}\inject-once.cpp" /Fe:"{2}" /Fo:"{3}" /link /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup /MACHINE:X64 /LTCG /OPT:REF /OPT:ICF /GUARD:CF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /Brepro /DEBUG:NONE /NODEFAULTLIB:libucrt.lib /DEFAULTLIB:ucrt.lib user32.lib psapi.lib' -f $wx, $InjDir, $OutExe, $ObjFile)
}
