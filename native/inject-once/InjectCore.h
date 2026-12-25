// InjectCore.h — Pure, unit-testable path, backoff, retry, and log-rotation helpers.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

inline wchar_t AsciiToLowerW(wchar_t c)
{
    if (c >= L'A' && c <= L'Z') {
        return static_cast<wchar_t>(c + (L'a' - L'A'));
    }
    return c;
}

inline bool EqualsIgnoreCaseW(const std::wstring& a, const std::wstring& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (AsciiToLowerW(a[i]) != AsciiToLowerW(b[i])) {
            return false;
        }
    }
    return true;
}

inline std::wstring StripExtendedPrefix(const std::wstring& path)
{
    if (path.size() >= 4 &&
        path[0] == L'\\' &&
        path[1] == L'\\' &&
        path[2] == L'?' &&
        path[3] == L'\\') {
        if (path.size() >= 8 &&
            AsciiToLowerW(path[4]) == L'u' &&
            AsciiToLowerW(path[5]) == L'n' &&
            AsciiToLowerW(path[6]) == L'c' &&
            path[7] == L'\\') {
            return L"\\\\" + path.substr(8);
        }
        return path.substr(4);
    }
    return path;
}

inline std::wstring TrimTrailingSlashesW(std::wstring path)
{
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) {
        if (path.size() == 3 && path[1] == L':') {
            break;
        }
        path.pop_back();
    }
    return path;
}

inline const wchar_t* ExtractLeafNameW(const wchar_t* path)
{
    if (!path) {
        return nullptr;
    }
    const wchar_t* leaf = path;
    for (const wchar_t* p = path; *p != L'\0'; ++p) {
        if (*p == L'\\' || *p == L'/') {
            leaf = p + 1;
        }
    }
    return leaf;
}

inline bool IsTaskbarClearModulePath(const wchar_t* modulePath)
{
    const wchar_t* leaf = ExtractLeafNameW(modulePath);
    if (!leaf || *leaf == L'\0') {
        return false;
    }
    return EqualsIgnoreCaseW(leaf, L"TaskbarClear.dll");
}

inline bool ValidateTrustedDllPath(
    const std::wstring& canonicalExeDir,
    const std::wstring& canonicalDllPath,
    bool exists)
{
    if (!exists || canonicalExeDir.empty() || canonicalDllPath.empty()) {
        return false;
    }

    std::wstring exeDir = TrimTrailingSlashesW(StripExtendedPrefix(canonicalExeDir));
    std::wstring dllPath = StripExtendedPrefix(canonicalDllPath);

    size_t sep = dllPath.find_last_of(L"\\/");
    if (sep == std::wstring::npos || sep + 1 >= dllPath.size()) {
        return false;
    }

    std::wstring leaf = dllPath.substr(sep + 1);
    if (!EqualsIgnoreCaseW(leaf, L"TaskbarClear.dll")) {
        return false;
    }

    std::wstring dllDir = (sep == 2 && dllPath[1] == L':')
        ? dllPath.substr(0, 3)
        : TrimTrailingSlashesW(dllPath.substr(0, sep));

    return EqualsIgnoreCaseW(exeDir, dllDir);
}

inline bool IsTrustedExplorerImagePath(
    const std::wstring& canonicalImagePath,
    const std::wstring& canonicalWindowsDir)
{
    if (canonicalImagePath.empty() || canonicalWindowsDir.empty()) {
        return false;
    }

    std::wstring winDir = TrimTrailingSlashesW(StripExtendedPrefix(canonicalWindowsDir));
    std::wstring imgPath = StripExtendedPrefix(canonicalImagePath);
    if (winDir.empty() || imgPath.empty()) {
        return false;
    }

    std::wstring expected = (winDir.back() == L'\\')
        ? (winDir + L"explorer.exe")
        : (winDir + L"\\explorer.exe");
    return EqualsIgnoreCaseW(imgPath, expected);
}

inline int ClampRetryAttempts(int attempts)
{
    if (attempts < 1) {
        return 1;
    }
    if (attempts > 20) {
        return 20;
    }
    return attempts;
}

inline int ClampRetryDelaySec(int delaySec)
{
    if (delaySec < 0) {
        return 0;
    }
    if (delaySec > 300) {
        return 300;
    }
    return delaySec;
}

inline bool ShouldTruncateOversizedLog(uint64_t fileSize, uint64_t maxRotateReadBytes = 4194304ULL)
{
    return fileSize >= maxRotateReadBytes;
}

inline bool IsSameProcessCreationTime(
    uint32_t lowA,
    uint32_t highA,
    uint32_t lowB,
    uint32_t highB)
{
    if ((lowA == 0u && highA == 0u) || (lowB == 0u && highB == 0u)) {
        return false;
    }
    return lowA == lowB && highA == highB;
}

inline uint32_t ComputeBackoffDelayMs(int attempt)
{
    if (attempt <= 0) {
        return 50u;
    }
    int shift = attempt > 4 ? 4 : attempt;
    uint32_t delay = 50u << shift;
    return delay > 500u ? 500u : delay;
}

inline std::string RotateLogContent(
    const std::string& content,
    size_t maxBytes = 65536,
    size_t keepLines = 100)
{
    if (content.size() <= maxBytes) {
        return content;
    }
    if (keepLines == 0 || maxBytes == 0) {
        return std::string();
    }

    size_t end = content.size();
    size_t pos = (end > 0 && content[end - 1] == '\n') ? (end - 1) : end;
    size_t linesFound = 0;

    while (pos > 0) {
        --pos;
        if (content[pos] == '\n') {
            ++linesFound;
            if (linesFound == keepLines) {
                ++pos;
                break;
            }
        }
    }

    std::string out = content.substr(pos);
    if (out.size() > maxBytes) {
        size_t minStart = out.size() - maxBytes;
        size_t nl = out.find('\n', minStart);
        if (nl != std::string::npos && nl + 1 < out.size()) {
            out = out.substr(nl + 1);
        } else {
            out = out.substr(minStart);
        }
    }
    return out;
}

template <typename AttemptFn, typename SleepFn>
inline int RunRetryLoop(
    int maxAttempts,
    int retryDelaySec,
    AttemptFn&& attemptFn,
    SleepFn&& sleepFn)
{
    if (maxAttempts < 1) {
        maxAttempts = 1;
    }
    if (retryDelaySec < 0) {
        retryDelaySec = 0;
    }

    int lastCode = 1;
    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        lastCode = attemptFn(attempt);
        if (lastCode == 0) {
            return 0;
        }
        if (attempt < maxAttempts) {
            sleepFn(retryDelaySec);
        }
    }
    return lastCode;
}

constexpr uint16_t kMachineUnknown = 0x0000u;
constexpr uint16_t kMachineAmd64   = 0x8664u;
constexpr uint16_t kMachineArm64   = 0xAA64u;
constexpr uint16_t kMachineI386    = 0x014Cu;

inline uint16_t ResolveEffectiveMachine(uint16_t processMachine, uint16_t nativeMachine)
{
    return (processMachine != kMachineUnknown) ? processMachine : nativeMachine;
}

inline bool IsCompatibleTargetArchitecture(
    uint16_t selfProcessMachine,
    uint16_t selfNativeMachine,
    uint16_t targetProcessMachine,
    uint16_t targetNativeMachine,
    uint16_t requiredMachine = kMachineAmd64)
{
    uint16_t selfEff = ResolveEffectiveMachine(selfProcessMachine, selfNativeMachine);
    uint16_t targetEff = ResolveEffectiveMachine(targetProcessMachine, targetNativeMachine);
    return selfEff == requiredMachine && targetEff == requiredMachine;
}
