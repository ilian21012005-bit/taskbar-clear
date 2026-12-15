// TaskbarClearCore.h — Pure, unit-testable XAML visual-tree helpers for TaskbarClear.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <xamlOM.h>
#include <atomic>
#include <climits>
#include <cwchar>

inline bool IsTargetTaskbarRect(const wchar_t* name, const wchar_t* type)
{
    if (!name || !type || name[0] != L'B') {
        return false;
    }
    if (wcsncmp(name, L"Background", 10) != 0) {
        return false;
    }
    const wchar_t* suffix = name + 10;
    if (wcscmp(suffix, L"Fill") != 0 &&
        wcscmp(suffix, L"Stroke") != 0) {
        return false;
    }
    return wcsstr(type, L"Rectangle") != nullptr;
}

inline bool FormatPrefixUIntW(wchar_t* dst, size_t cap, const wchar_t* prefix, unsigned long value)
{
    if (!dst || cap == 0) {
        return false;
    }
    if (!prefix) {
        dst[0] = L'\0';
        return false;
    }

    size_t idx = 0;
    while (prefix[idx] != L'\0') {
        if (idx + 1 >= cap) {
            dst[0] = L'\0';
            return false;
        }
        dst[idx] = prefix[idx];
        ++idx;
    }

    wchar_t digits[32];
    size_t digitCount = 0;
    do {
        digits[digitCount++] = static_cast<wchar_t>(L'0' + (value % 10UL));
        value /= 10UL;
    } while (value != 0UL && digitCount < (sizeof(digits) / sizeof(digits[0])));

    if (idx + digitCount >= cap) {
        dst[0] = L'\0';
        return false;
    }

    while (digitCount > 0) {
        dst[idx++] = digits[--digitCount];
    }
    dst[idx] = L'\0';
    return true;
}

inline void FreePropertyChain(
    _In_reads_opt_(srcCount) PropertyChainSource* pSources,
    unsigned int srcCount,
    _In_reads_opt_(propCount) PropertyChainValue* pValues,
    unsigned int propCount)
{
    // IVisualTreeService::GetPropertyValuesChain (xamlOM.h) initializes all returned
    // [out, size_is] elements; EspXEngine reports false-positive C6001 on p >= 1.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 6001)
#endif
    if (pValues) {
        for (unsigned int p = 0; p < propCount; ++p) {
            if (pValues[p].PropertyName) SysFreeString(pValues[p].PropertyName);
            if (pValues[p].Value) SysFreeString(pValues[p].Value);
            if (pValues[p].Type) SysFreeString(pValues[p].Type);
            if (pValues[p].DeclaringType) SysFreeString(pValues[p].DeclaringType);
            if (pValues[p].ValueType) SysFreeString(pValues[p].ValueType);
            if (pValues[p].ItemType) SysFreeString(pValues[p].ItemType);
        }
        CoTaskMemFree(pValues);
    }
    if (pSources) {
        for (unsigned int s = 0; s < srcCount; ++s) {
            if (pSources[s].Name) SysFreeString(pSources[s].Name);
            if (pSources[s].TargetType) SysFreeString(pSources[s].TargetType);
        }
        CoTaskMemFree(pSources);
    }
#ifdef _MSC_VER
#pragma warning(pop)
#endif
}

template <typename TreeService>
inline bool ApplyClearToRectangle(
    TreeService* service,
    InstanceHandle handle,
    std::atomic<unsigned int>& opacityPropIdx,
    std::atomic<unsigned int>& fillPropIdx)
{
    if (!service || handle == 0) {
        return false;
    }

    auto resolveIndices = [&]() {
        unsigned int propCount = 0;
        PropertyChainSource* pSources = nullptr;
        unsigned int srcCount = 0;
        PropertyChainValue* pValues = nullptr;

        HRESULT hr = service->GetPropertyValuesChain(handle, &srcCount, &pSources, &propCount, &pValues);
        if (FAILED(hr)) {
            return;
        }

        unsigned int fillIdx = UINT_MAX;
        unsigned int opacityIdx = UINT_MAX;

        if (pValues) {
            for (unsigned int p = 0; p < propCount; ++p) {
                if (pValues[p].PropertyName) {
                    if (fillIdx == UINT_MAX && wcscmp(pValues[p].PropertyName, L"Fill") == 0) {
                        fillIdx = pValues[p].Index;
                    } else if (opacityIdx == UINT_MAX && wcscmp(pValues[p].PropertyName, L"Opacity") == 0) {
                        opacityIdx = pValues[p].Index;
                    }
                    if (fillIdx != UINT_MAX && opacityIdx != UINT_MAX) {
                        break;
                    }
                }
            }
        }

        if (opacityIdx != UINT_MAX) opacityPropIdx.store(opacityIdx, std::memory_order_relaxed);
        if (fillIdx != UINT_MAX) fillPropIdx.store(fillIdx, std::memory_order_relaxed);

        FreePropertyChain(pSources, srcCount, pValues, propCount);
    };

    auto setStringProp = [&](unsigned int propIdx, const wchar_t* typeName, const wchar_t* valStr) -> bool {
        if (propIdx == UINT_MAX) {
            return false;
        }
        BSTR bstrType = SysAllocString(typeName);
        BSTR bstrVal = SysAllocString(valStr);
        if (!bstrType || !bstrVal) {
            SysFreeString(bstrType);
            SysFreeString(bstrVal);
            return false;
        }
        InstanceHandle hValue = 0;
        HRESULT hr = service->CreateInstance(bstrType, bstrVal, &hValue);
        SysFreeString(bstrType);
        SysFreeString(bstrVal);
        if (FAILED(hr)) {
            return false;
        }
        hr = service->SetProperty(handle, hValue, propIdx);
        return SUCCEEDED(hr);
    };

    auto applyExact = [&]() -> bool {
        unsigned int opIdx = opacityPropIdx.load(std::memory_order_relaxed);
        unsigned int flIdx = fillPropIdx.load(std::memory_order_relaxed);
        if (opIdx == UINT_MAX || flIdx == UINT_MAX) {
            return false;
        }
        bool okOpacity = setStringProp(opIdx, L"Double", L"0");
        bool okFill = setStringProp(flIdx, L"Windows.UI.Xaml.Media.SolidColorBrush", L"Transparent");
        return okOpacity && okFill;
    };

    auto applyAvailable = [&]() -> bool {
        unsigned int opIdx = opacityPropIdx.load(std::memory_order_relaxed);
        unsigned int flIdx = fillPropIdx.load(std::memory_order_relaxed);
        if (opIdx == UINT_MAX && flIdx == UINT_MAX) {
            return false;
        }
        bool okOpacity = (opIdx == UINT_MAX) ? true : setStringProp(opIdx, L"Double", L"0");
        bool okFill = (flIdx == UINT_MAX) ? true : setStringProp(flIdx, L"Windows.UI.Xaml.Media.SolidColorBrush", L"Transparent");
        return okOpacity && okFill;
    };

    if (opacityPropIdx.load(std::memory_order_relaxed) != UINT_MAX &&
        fillPropIdx.load(std::memory_order_relaxed) != UINT_MAX) {
        if (applyExact()) {
            return true;
        }
    }

    opacityPropIdx.store(UINT_MAX, std::memory_order_relaxed);
    fillPropIdx.store(UINT_MAX, std::memory_order_relaxed);
    resolveIndices();
    return applyAvailable();
}

inline bool ShouldContinueIxdeRetries(
    unsigned int completedAttempts,
    unsigned int consecutiveTimeouts,
    ULONGLONG elapsedMs,
    unsigned int maxAttempts = 60,
    unsigned int maxConsecutiveTimeouts = 2,
    ULONGLONG maxTotalMs = 90000ULL)
{
    return completedAttempts < maxAttempts &&
           consecutiveTimeouts < maxConsecutiveTimeouts &&
           elapsedMs < maxTotalMs;
}
