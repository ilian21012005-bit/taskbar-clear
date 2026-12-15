// inject-once.cpp — LoadLibrary TaskbarClear.dll into explorer.exe, then exit.
// Supports --logon mode (native retry + bounded log rotation without spawning PowerShell).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include "InjectCore.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "psapi.lib")

static std::string FormatWin32Error(const char* msg, DWORD err)
{
    char buf[256];
    _snprintf_s(buf, _TRUNCATE, "ERREUR: %s (GetLastError=%lu)", msg, static_cast<unsigned long>(err));
    return std::string(buf);
}

static std::wstring GetExePathDynamic()
{
    std::vector<wchar_t> buf(260);
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return L"";
        }
        if (len < buf.size() - 1) {
            return std::wstring(buf.data(), len);
        }
        if (buf.size() >= 32768) {
            return L"";
        }
        buf.resize(buf.size() * 2);
    }
}

static std::wstring GetCanonicalPath(const std::wstring& path, bool isDir)
{
    DWORD flags = isDir ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL;
    HANDLE h = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        flags,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return L"";
    }

    DWORD needed = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        CloseHandle(h);
        return L"";
    }

    std::wstring out(needed, L'\0');
    DWORD written = GetFinalPathNameByHandleW(h, &out[0], needed, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (written == 0 || written >= needed) {
        return L"";
    }
    out.resize(written);
    return StripExtendedPrefix(out);
}

static bool ResolveTrustedDll(std::wstring& outDllPath)
{
    std::wstring exePath = GetExePathDynamic();
    size_t slash = exePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return false;
    }

    std::wstring rawExeDir = exePath.substr(0, slash);
    if (rawExeDir.size() == 2 && rawExeDir[1] == L':') {
        rawExeDir.push_back(L'\\');
    }
    std::wstring rawDllPath = exePath.substr(0, slash + 1) + L"TaskbarClear.dll";

    std::wstring canonicalExeDir = GetCanonicalPath(rawExeDir, true);
    std::wstring canonicalDll = GetCanonicalPath(rawDllPath, false);
    if (!ValidateTrustedDllPath(canonicalExeDir, canonicalDll, true)) {
        return false;
    }
    outDllPath = canonicalDll;
    return true;
}

static DWORD FindExplorerPid()
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) {
        return 0;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    return pid;
}

static bool AlreadyLoaded(DWORD pid)
{
    wchar_t markerName[64];
    swprintf_s(markerName, L"Local\\TaskbarClear_Loaded_%lu", static_cast<unsigned long>(pid));
    HANDLE hMarker = OpenEventW(SYNCHRONIZE, FALSE, markerName);
    if (hMarker) {
        CloseHandle(hMarker);
        return true;
    }

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProcess) {
        return false;
    }

    std::vector<HMODULE> modules(512);
    DWORD needed = 0;
    for (int pass = 0; pass < 3; ++pass) {
        DWORD capBytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!EnumProcessModules(hProcess, modules.data(), capBytes, &needed)) {
            CloseHandle(hProcess);
            return false;
        }
        if (needed <= capBytes || modules.size() >= 16384) {
            break;
        }
        size_t nextCount = static_cast<size_t>(needed / sizeof(HMODULE)) + 64;
        modules.resize(nextCount > 16384 ? 16384 : nextCount);
    }

    DWORD capBytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
    DWORD count = (std::min)(needed, capBytes) / static_cast<DWORD>(sizeof(HMODULE));
    wchar_t modulePath[MAX_PATH];
    for (DWORD i = 0; i < count; ++i) {
        if (GetModuleFileNameExW(hProcess, modules[i], modulePath, MAX_PATH) &&
            IsTaskbarClearModulePath(modulePath)) {
            CloseHandle(hProcess);
            return true;
        }
    }

    CloseHandle(hProcess);
    return false;
}

typedef BOOL(WINAPI* PFN_IsWow64Process2)(HANDLE hProcess, USHORT* pProcessMachine, USHORT* pNativeMachine);

static bool CheckExplorerArchitecture(HANDLE hProcess, std::string& summary)
{
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto pfnIsWow64Process2 = k32
        ? reinterpret_cast<PFN_IsWow64Process2>(GetProcAddress(k32, "IsWow64Process2"))
        : nullptr;
    if (!pfnIsWow64Process2) {
        return true;
    }

    USHORT selfProc = 0;
    USHORT selfNative = 0;
    USHORT targetProc = 0;
    USHORT targetNative = 0;
    if (!pfnIsWow64Process2(GetCurrentProcess(), &selfProc, &selfNative) ||
        !pfnIsWow64Process2(hProcess, &targetProc, &targetNative)) {
        return true;
    }

    if (!IsCompatibleTargetArchitecture(selfProc, selfNative, targetProc, targetNative)) {
        char buf[192];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "ERREUR: architecture incompatible (self=0x%04X/0x%04X, explorer=0x%04X/0x%04X, x64 requis)",
            static_cast<unsigned>(selfProc),
            static_cast<unsigned>(selfNative),
            static_cast<unsigned>(targetProc),
            static_cast<unsigned>(targetNative));
        summary = buf;
        return false;
    }
    return true;
}

static bool Inject(DWORD pid, const std::wstring& dllPath, std::string& summary)
{
    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        pid);
    if (!hProcess) {
        summary = FormatWin32Error("OpenProcess(explorer)", GetLastError());
        return false;
    }

    if (!CheckExplorerArchitecture(hProcess, summary)) {
        CloseHandle(hProcess);
        return false;
    }

    size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(hProcess, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        summary = FormatWin32Error("VirtualAllocEx", GetLastError());
        CloseHandle(hProcess);
        return false;
    }

    if (!WriteProcessMemory(hProcess, remote, dllPath.c_str(), bytes, nullptr)) {
        summary = FormatWin32Error("WriteProcessMemory", GetLastError());
        VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLib = k32
        ? reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"))
        : nullptr;
    if (!loadLib) {
        summary = FormatWin32Error("GetProcAddress(LoadLibraryW)", GetLastError());
        VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!hThread) {
        summary = FormatWin32Error("CreateRemoteThread", GetLastError());
        VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
        CloseHandle(hProcess);
        return false;
    }

    DWORD waitRes = WaitForSingleObject(hThread, 10000);
    if (waitRes != WAIT_OBJECT_0) {
        DWORD err = (waitRes == WAIT_FAILED) ? GetLastError() : WAIT_TIMEOUT;
        // Intentionally leak `remote` so an in-flight LoadLibraryW thread cannot hit a UAF.
        CloseHandle(hThread);
        CloseHandle(hProcess);
        summary = FormatWin32Error("WaitForSingleObject(LoadLibraryW)", err);
        return false;
    }

    DWORD exitCode = 0;
    BOOL gotExit = GetExitCodeThread(hThread, &exitCode);
    CloseHandle(hThread);
    VirtualFreeEx(hProcess, remote, 0, MEM_RELEASE);
    CloseHandle(hProcess);

    if (!gotExit) {
        exitCode = 0;
    }

    if (exitCode == 0 && !AlreadyLoaded(pid)) {
        summary = "ERREUR: LoadLibraryW a retourne NULL dans explorer (GetLastError=0)";
        return false;
    }

    char buf[160];
    _snprintf_s(
        buf,
        _TRUNCATE,
        "OK  TaskbarClear injecte dans explorer PID %lu (module=0x%lX), sortie.",
        static_cast<unsigned long>(pid),
        static_cast<unsigned long>(exitCode));
    summary = buf;
    return true;
}

static int RunSingleAttempt(const std::wstring& dllPath, std::string& summary)
{
    ULONGLONG start = GetTickCount64();
    DWORD pid = 0;
    int waitAttempt = 0;
    while ((pid = FindExplorerPid()) == 0) {
        if (GetTickCount64() - start >= 30000ULL) {
            break;
        }
        Sleep(ComputeBackoffDelayMs(waitAttempt++));
    }

    if (!pid) {
        summary = "ERREUR: Shell_TrayWnd / explorer introuvable (GetLastError=0)";
        return 1;
    }

    if (AlreadyLoaded(pid)) {
        char buf[128];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "OK  TaskbarClear deja charge dans explorer PID %lu, sortie.",
            static_cast<unsigned long>(pid));
        summary = buf;
        return 0;
    }

    return Inject(pid, dllPath, summary) ? 0 : 2;
}

static void AppendLogonLine(const std::string& line)
{
    wchar_t localAppData[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return;
    }

    std::wstring dir = std::wstring(localAppData) + L"\\transparent-taskbar";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring logPath = dir + L"\\inject-at-logon.log";

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char entry[640];
    int n = _snprintf_s(
        entry,
        _TRUNCATE,
        "%04u-%02u-%02u %02u:%02u:%02u  %s\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        line.c_str());
    if (n <= 0) {
        return;
    }

    HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\TaskbarClear_LogMutex");
    bool locked = false;
    if (hMutex) {
        DWORD w = WaitForSingleObject(hMutex, 1000);
        locked = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
    }

    std::string existing;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG fileSize = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (fileSize > 65536ULL && fileSize < 4194304ULL) {
            HANDLE hRead = CreateFileW(
                logPath.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (hRead != INVALID_HANDLE_VALUE) {
                existing.resize(static_cast<size_t>(fileSize));
                DWORD readBytes = 0;
                if (ReadFile(hRead, &existing[0], static_cast<DWORD>(existing.size()), &readBytes, nullptr)) {
                    existing.resize(readBytes);
                } else {
                    existing.clear();
                }
                CloseHandle(hRead);
            }
        }
    }

    if (!existing.empty()) {
        std::string rotated = RotateLogContent(existing, 65536, 100);
        HANDLE hTrunc = CreateFileW(
            logPath.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (hTrunc != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            if (!rotated.empty()) {
                WriteFile(hTrunc, rotated.data(), static_cast<DWORD>(rotated.size()), &written, nullptr);
            }
            CloseHandle(hTrunc);
        }
    }

    HANDLE hAppend = CreateFileW(
        logPath.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hAppend != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hAppend, entry, static_cast<DWORD>(n), &written, nullptr);
        CloseHandle(hAppend);
    }

    if (hMutex) {
        if (locked) {
            ReleaseMutex(hMutex);
        }
        CloseHandle(hMutex);
    }
}

static void AttachParentConsoleIfInteractive()
{
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
    bool outRedirected = (hOut != nullptr && hOut != INVALID_HANDLE_VALUE && GetFileType(hOut) != FILE_TYPE_UNKNOWN);
    bool errRedirected = (hErr != nullptr && hErr != INVALID_HANDLE_VALUE && GetFileType(hErr) != FILE_TYPE_UNKNOWN);
    if (outRedirected && errRedirected) {
        return;
    }
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        return;
    }
    FILE* dummy = nullptr;
    if (!outRedirected) {
        freopen_s(&dummy, "CONOUT$", "w", stdout);
    }
    if (!errRedirected) {
        freopen_s(&dummy, "CONOUT$", "w", stderr);
    }
}

int wmain(int argc, wchar_t** argv)
{
    bool logonMode = false;
    int maxAttempts = 3;
    int delaySec = 12;

    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--logon") == 0) {
            logonMode = true;
        } else if (wcscmp(argv[i], L"--attempts") == 0 && i + 1 < argc) {
            maxAttempts = _wtoi(argv[++i]);
        } else if (wcscmp(argv[i], L"--delay-sec") == 0 && i + 1 < argc) {
            delaySec = _wtoi(argv[++i]);
        }
    }

    if (!logonMode) {
        AttachParentConsoleIfInteractive();
    }

    std::wstring dllPath;
    if (!ResolveTrustedDll(dllPath)) {
        const char* msg = "TaskbarClear.dll introuvable ou chemin non autorise (bin\\ adjacent a inject-once.exe)";
        fprintf(stderr, "ERREUR: %s\nCherche uniquement: <dossier de inject-once.exe>\\TaskbarClear.dll\n", msg);
        if (logonMode) {
            AppendLogonLine(std::string("ERREUR: ") + msg);
        }
        return 1;
    }

    if (!logonMode) {
        std::string summary;
        int rc = RunSingleAttempt(dllPath, summary);
        if (rc == 0) {
            printf("%s\n", summary.c_str());
        } else {
            fprintf(stderr, "%s\n", summary.c_str());
        }
        return rc;
    }

    return RunRetryLoop(
        maxAttempts,
        delaySec,
        [&](int attempt) -> int {
            std::string summary;
            int rc = RunSingleAttempt(dllPath, summary);
            char logBuf[512];
            _snprintf_s(
                logBuf,
                _TRUNCATE,
                "attempt=%d/%d exit=%d %s",
                attempt,
                maxAttempts < 1 ? 1 : maxAttempts,
                rc,
                summary.c_str());
            AppendLogonLine(logBuf);
            if (rc == 0) {
                printf("%s\n", summary.c_str());
            } else {
                fprintf(stderr, "%s\n", summary.c_str());
            }
            return rc;
        },
        [](int sec) {
            Sleep(static_cast<DWORD>(sec) * 1000u);
        });
}
