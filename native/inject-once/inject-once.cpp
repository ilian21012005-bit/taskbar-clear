// inject-once.cpp — LoadLibrary TaskbarClear.dll into explorer.exe, then exit.
// Supports --logon mode (native retry + bounded log rotation without spawning PowerShell).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include "InjectCore.h"
#include "../TaskbarClear/TaskbarClearStatus.h"
#include <algorithm>
#include <cstdint>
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

static bool VerifyTargetIsSystemExplorer(HANDLE hProcess, std::string& summary)
{
    wchar_t imageBuf[1024];
    DWORD imageLen = static_cast<DWORD>(sizeof(imageBuf) / sizeof(imageBuf[0]));
    if (!QueryFullProcessImageNameW(hProcess, 0, imageBuf, &imageLen) || imageLen == 0) {
        summary = FormatWin32Error("QueryFullProcessImageNameW(explorer)", GetLastError());
        return false;
    }

    wchar_t winDirBuf[MAX_PATH];
    UINT winDirLen = GetWindowsDirectoryW(winDirBuf, MAX_PATH);
    if (winDirLen == 0 || winDirLen >= MAX_PATH) {
        summary = FormatWin32Error("GetWindowsDirectoryW", GetLastError());
        return false;
    }

    std::wstring imagePath(imageBuf, imageLen);
    std::wstring winDir(winDirBuf, winDirLen);
    std::wstring canonicalImage = GetCanonicalPath(imagePath, false);
    std::wstring canonicalWinDir = GetCanonicalPath(winDir, true);
    if (canonicalImage.empty() || canonicalWinDir.empty()) {
        summary = "ERREUR: impossible de canoniser le chemin du processus cible";
        return false;
    }

    if (!IsTrustedExplorerImagePath(canonicalImage, canonicalWinDir)) {
        summary = "ERREUR: processus cible non autorise (attendu: %SystemRoot%\\explorer.exe)";
        return false;
    }
    return true;
}

static bool FindLoadedTaskbarClearModule(
    DWORD pid,
    HMODULE& outRemoteBase,
    std::wstring& outRemotePath,
    FILETIME* outCreationTime = nullptr)
{
    outRemoteBase = nullptr;
    outRemotePath.clear();
    if (outCreationTime) {
        outCreationTime->dwLowDateTime = 0;
        outCreationTime->dwHighDateTime = 0;
    }

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProcess) {
        return false;
    }

    std::string ignoredSummary;
    if (!VerifyTargetIsSystemExplorer(hProcess, ignoredSummary)) {
        CloseHandle(hProcess);
        return false;
    }

    FILETIME createTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!GetProcessTimes(hProcess, &createTime, &exitTime, &kernelTime, &userTime)) {
        CloseHandle(hProcess);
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
    wchar_t modulePath[1024];
    for (DWORD i = 0; i < count; ++i) {
        if (GetModuleFileNameExW(hProcess, modules[i], modulePath, 1024) &&
            IsTaskbarClearModulePath(modulePath)) {
            outRemoteBase = modules[i];
            outRemotePath = modulePath;
            if (outCreationTime) {
                *outCreationTime = createTime;
            }
            CloseHandle(hProcess);
            return true;
        }
    }

    CloseHandle(hProcess);
    return false;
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

    HMODULE remoteBase = nullptr;
    std::wstring remotePath;
    return FindLoadedTaskbarClearModule(pid, remoteBase, remotePath);
}

static bool ReadTapStatus(DWORD pid, TaskbarClearStatus& outStatus)
{
    wchar_t mapName[64];
    swprintf_s(mapName, L"Local\\TaskbarClear_Status_%lu", static_cast<unsigned long>(pid));
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, mapName);
    if (!hMap) {
        return false;
    }

    void* rawView = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TaskbarClearStatus));
    if (!rawView) {
        CloseHandle(hMap);
        return false;
    }

    const volatile auto* view = static_cast<const volatile TaskbarClearStatus*>(rawView);
    uint32_t ver = view->version;
    if (ver != kTaskbarClearStatusVersion) {
        UnmapViewOfFile(rawView);
        CloseHandle(hMap);
        return false;
    }

    outStatus.version = ver;
    outStatus.inProgress = view->inProgress;
    outStatus.stage = view->stage;
    outStatus.lastHr = view->lastHr;
    outStatus.attempts = view->attempts;
    outStatus.totalElements = view->totalElements;
    outStatus.matchedRects = view->matchedRects;
    outStatus.appliedRects = view->appliedRects;
    outStatus.firstHr = view->firstHr;
    outStatus.ixdeOkCount = view->ixdeOkCount;
    outStatus.factoryCalls = view->factoryCalls;
    outStatus.siteCalls = view->siteCalls;

    UnmapViewOfFile(rawView);
    CloseHandle(hMap);
    return true;
}

static bool WaitForTapReady(DWORD pid, DWORD timeoutMs, TaskbarClearStatus& outStatus)
{
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (ReadTapStatus(pid, outStatus)) {
            if (IsTapActiveStage(outStatus.stage)) {
                ULONGLONG graceStart = GetTickCount64();
                while (outStatus.appliedRects <= 0 && (GetTickCount64() - graceStart) < 600ULL) {
                    Sleep(50);
                    if (!ReadTapStatus(pid, outStatus)) {
                        break;
                    }
                }
                return true;
            }
            if (outStatus.inProgress == 0 && outStatus.stage == StageFailed) {
                return false;
            }
        }

        if (GetTickCount64() - start >= timeoutMs) {
            return ReadTapStatus(pid, outStatus) && IsTapActiveStage(outStatus.stage);
        }
        Sleep(100);
    }
}

static std::string FormatTapFailureSummary(const char* prefix, DWORD pid, const TaskbarClearStatus& status)
{
    char buf[320];
    _snprintf_s(
        buf,
        _TRUNCATE,
        "%s PID %lu (stage=%s, hr=0x%08lX, firstHr=0x%08lX, ixdeOk=%ld, factory=%ld, site=%ld, attempts=%ld, elements=%ld, matched=%ld, applied=%ld)",
        prefix,
        static_cast<unsigned long>(pid),
        TaskbarClearStageName(status.stage),
        static_cast<unsigned long>(status.lastHr),
        static_cast<unsigned long>(status.firstHr),
        static_cast<long>(status.ixdeOkCount),
        static_cast<long>(status.factoryCalls),
        static_cast<long>(status.siteCalls),
        static_cast<long>(status.attempts),
        static_cast<long>(status.totalElements),
        static_cast<long>(status.matchedRects),
        static_cast<long>(status.appliedRects));
    return std::string(buf);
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

static bool Inject(DWORD pid, const std::wstring& dllPath, DWORD& outModuleLow, std::string& summary)
{
    outModuleLow = 0;

    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        pid);
    if (!hProcess) {
        summary = FormatWin32Error("OpenProcess(explorer)", GetLastError());
        return false;
    }

    if (!VerifyTargetIsSystemExplorer(hProcess, summary)) {
        CloseHandle(hProcess);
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

    outModuleLow = exitCode;
    return true;
}

static bool TriggerRemoteRetry(
    DWORD pid,
    HMODULE remoteBase,
    const std::wstring& remotePath,
    const FILETIME& expectedCreationTime,
    const std::wstring& dllPath,
    std::string& summary)
{
    std::wstring canonicalRemote = GetCanonicalPath(remotePath, false);
    if (canonicalRemote.empty() || !EqualsIgnoreCaseW(canonicalRemote, dllPath)) {
        char buf[192];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "ERREUR: ancienne version de TaskbarClear.dll chargee dans explorer PID %lu - redemarrer explorer.exe puis relancer apply.cmd",
            static_cast<unsigned long>(pid));
        summary = buf;
        return false;
    }

    HMODULE localMod = LoadLibraryExW(dllPath.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!localMod) {
        summary = FormatWin32Error("LoadLibraryExW(TaskbarClear.dll)", GetLastError());
        return false;
    }

    FARPROC localProc = GetProcAddress(localMod, "TaskbarClearRetry");
    uintptr_t modAddr = reinterpret_cast<uintptr_t>(localMod);
    uintptr_t procAddr = reinterpret_cast<uintptr_t>(localProc);
    if (!localProc || procAddr < modAddr) {
        DWORD err = GetLastError();
        FreeLibrary(localMod);
        summary = FormatWin32Error("GetProcAddress(TaskbarClearRetry)", err);
        return false;
    }
    uintptr_t rva = procAddr - modAddr;
    FreeLibrary(localMod);

    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        pid);
    if (!hProcess) {
        summary = FormatWin32Error("OpenProcess(explorer)", GetLastError());
        return false;
    }

    if (!VerifyTargetIsSystemExplorer(hProcess, summary)) {
        CloseHandle(hProcess);
        return false;
    }

    FILETIME curCreate{};
    FILETIME curExit{};
    FILETIME curKernel{};
    FILETIME curUser{};
    if (!GetProcessTimes(hProcess, &curCreate, &curExit, &curKernel, &curUser) ||
        !IsSameProcessCreationTime(
            curCreate.dwLowDateTime,
            curCreate.dwHighDateTime,
            expectedCreationTime.dwLowDateTime,
            expectedCreationTime.dwHighDateTime)) {
        CloseHandle(hProcess);
        summary = "ERREUR: processus explorer remplace entre inspection et relance (PID reutilise)";
        return false;
    }

    if (!CheckExplorerArchitecture(hProcess, summary)) {
        CloseHandle(hProcess);
        return false;
    }

    auto remoteRetry = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        reinterpret_cast<uintptr_t>(remoteBase) + rva);
    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0, remoteRetry, nullptr, 0, nullptr);
    if (!hThread) {
        summary = FormatWin32Error("CreateRemoteThread(TaskbarClearRetry)", GetLastError());
        CloseHandle(hProcess);
        return false;
    }

    DWORD waitRes = WaitForSingleObject(hThread, 5000);
    if (waitRes != WAIT_OBJECT_0) {
        DWORD err = (waitRes == WAIT_FAILED) ? GetLastError() : WAIT_TIMEOUT;
        CloseHandle(hThread);
        CloseHandle(hProcess);
        summary = FormatWin32Error("WaitForSingleObject(TaskbarClearRetry)", err);
        return false;
    }

    CloseHandle(hThread);
    CloseHandle(hProcess);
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

    TaskbarClearStatus status{};
    bool hasStatus = ReadTapStatus(pid, status);
    if (hasStatus && IsTapActiveStage(status.stage)) {
        char buf[192];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "OK  TaskbarClear deja actif dans explorer PID %lu (stage=%s, matched=%ld, applied=%ld), sortie.",
            static_cast<unsigned long>(pid),
            TaskbarClearStageName(status.stage),
            static_cast<long>(status.matchedRects),
            static_cast<long>(status.appliedRects));
        summary = buf;
        return 0;
    }

    HMODULE remoteBase = nullptr;
    std::wstring remotePath;
    FILETIME remoteCreationTime{};
    bool hasModule = FindLoadedTaskbarClearModule(pid, remoteBase, remotePath, &remoteCreationTime);
    if (hasModule && hasStatus) {
        if (status.inProgress == 0) {
            if (!TriggerRemoteRetry(pid, remoteBase, remotePath, remoteCreationTime, dllPath, summary)) {
                return 2;
            }
        }
        if (WaitForTapReady(pid, 25000, status)) {
            char buf[224];
            _snprintf_s(
                buf,
                _TRUNCATE,
                "OK  TaskbarClear reactive dans explorer PID %lu (stage=%s, attempts=%ld, matched=%ld, applied=%ld), sortie.",
                static_cast<unsigned long>(pid),
                TaskbarClearStageName(status.stage),
                static_cast<long>(status.attempts),
                static_cast<long>(status.matchedRects),
                static_cast<long>(status.appliedRects));
            summary = buf;
            return 0;
        }
        summary = FormatTapFailureSummary("ERREUR: TAP echec dans explorer", pid, status);
        return 3;
    }

    if (hasModule && !hasStatus) {
        char buf[224];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "ERREUR: ancienne TaskbarClear.dll chargee dans explorer PID %lu (sans diagnostic) - redemarrer explorer.exe puis relancer apply.cmd",
            static_cast<unsigned long>(pid));
        summary = buf;
        return 4;
    }

    DWORD modLow = 0;
    if (!Inject(pid, dllPath, modLow, summary)) {
        return 2;
    }

    if (WaitForTapReady(pid, 25000, status)) {
        char buf[224];
        _snprintf_s(
            buf,
            _TRUNCATE,
            "OK  TaskbarClear actif dans explorer PID %lu (module=0x%lX, attempts=%ld, matched=%ld, applied=%ld), sortie.",
            static_cast<unsigned long>(pid),
            static_cast<unsigned long>(modLow),
            static_cast<long>(status.attempts),
            static_cast<long>(status.matchedRects),
            static_cast<long>(status.appliedRects));
        summary = buf;
        return 0;
    }

    if (ReadTapStatus(pid, status)) {
        if (IsTapActiveStage(status.stage)) {
            char buf[224];
            _snprintf_s(
                buf,
                _TRUNCATE,
                "OK  TaskbarClear actif dans explorer PID %lu (module=0x%lX, attempts=%ld, matched=%ld, applied=%ld), sortie.",
                static_cast<unsigned long>(pid),
                static_cast<unsigned long>(modLow),
                static_cast<long>(status.attempts),
                static_cast<long>(status.matchedRects),
                static_cast<long>(status.appliedRects));
            summary = buf;
            return 0;
        }
        summary = FormatTapFailureSummary("ERREUR: TAP echec apres injection dans explorer", pid, status);
        return 3;
    }

    char buf[160];
    _snprintf_s(
        buf,
        _TRUNCATE,
        "ERREUR: TaskbarClear injecte dans explorer PID %lu mais statut TAP indisponible",
        static_cast<unsigned long>(pid));
    summary = buf;
    return 3;
}

static void AppendLogonLine(const std::string& line)
{
    wchar_t localAppData[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return;
    }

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
    if (!hMutex) {
        return;
    }
    DWORD waitRes = WaitForSingleObject(hMutex, 1000);
    bool locked = (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED);
    if (!locked) {
        CloseHandle(hMutex);
        return;
    }

    struct MutexGuard {
        HANDLE handle;
        explicit MutexGuard(HANDLE h) : handle(h) {}
        ~MutexGuard()
        {
            ReleaseMutex(handle);
            CloseHandle(handle);
        }
    } mutexGuard(hMutex);

    std::wstring dir = std::wstring(localAppData) + L"\\transparent-taskbar";
    CreateDirectoryW(dir.c_str(), nullptr);

    // Verification du repertoire sur handle ouvert sans suivre les reparse points (evite TOCTOU).
    HANDLE hDir = CreateFileW(
        dir.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        return;
    }
    BY_HANDLE_FILE_INFORMATION dirInfo{};
    BOOL gotDirInfo = GetFileInformationByHandle(hDir, &dirInfo);
    CloseHandle(hDir);
    if (!gotDirInfo ||
        (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return;
    }

    std::wstring logPath = dir + L"\\inject-at-logon.log";
    HANDLE hLog = CreateFileW(
        logPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hLog == INVALID_HANDLE_VALUE) {
        return;
    }

    BY_HANDLE_FILE_INFORMATION logInfo{};
    if (!GetFileInformationByHandle(hLog, &logInfo) ||
        (logInfo.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        CloseHandle(hLog);
        return;
    }

    ULONGLONG fileSize = (static_cast<ULONGLONG>(logInfo.nFileSizeHigh) << 32) | logInfo.nFileSizeLow;
    bool needRotate = false;
    std::string rotated;
    if (ShouldTruncateOversizedLog(fileSize)) {
        needRotate = true;
    } else if (fileSize > 65536ULL) {
        std::string existing(static_cast<size_t>(fileSize), '\0');
        DWORD readBytes = 0;
        if (ReadFile(hLog, &existing[0], static_cast<DWORD>(existing.size()), &readBytes, nullptr) && readBytes > 0) {
            existing.resize(readBytes);
            rotated = RotateLogContent(existing, 65536, 100);
            needRotate = true;
        }
    }

    LARGE_INTEGER zero{};
    if (needRotate) {
        if (SetFilePointerEx(hLog, zero, nullptr, FILE_BEGIN) && SetEndOfFile(hLog)) {
            if (!rotated.empty()) {
                DWORD written = 0;
                WriteFile(hLog, rotated.data(), static_cast<DWORD>(rotated.size()), &written, nullptr);
            }
        }
    }

    if (SetFilePointerEx(hLog, zero, nullptr, FILE_END)) {
        DWORD written = 0;
        WriteFile(hLog, entry, static_cast<DWORD>(n), &written, nullptr);
    }

    CloseHandle(hLog);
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
            maxAttempts = ClampRetryAttempts(_wtoi(argv[++i]));
        } else if (wcscmp(argv[i], L"--delay-sec") == 0 && i + 1 < argc) {
            delaySec = ClampRetryDelaySec(_wtoi(argv[++i]));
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
            char logBuf[640];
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
