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
    if (!name || !type) {
        return false;
    }
    if (wcscmp(name, L"BackgroundFill") != 0 &&
        wcscmp(name, L"BackgroundStroke") != 0) {
        return false;
    }
    return wcsstr(type, L"Rectangle") != nullptr;
}

inline void FreePropertyChain(
    PropertyChainSource* pSources,
    unsigned int srcCount,
    PropertyChainValue* pValues,
    unsigned int propCount)
{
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
            FreePropertyChain(pSources, srcCount, pValues, propCount);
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

    auto applyOnce = [&]() -> bool {
        unsigned int opIdx = opacityPropIdx.load(std::memory_order_relaxed);
        unsigned int flIdx = fillPropIdx.load(std::memory_order_relaxed);
        if (opIdx == UINT_MAX || flIdx == UINT_MAX) {
            return false;
        }
        bool okOpacity = setStringProp(opIdx, L"Double", L"0");
        bool okFill = setStringProp(flIdx, L"Windows.UI.Xaml.Media.SolidColorBrush", L"Transparent");
        return okOpacity && okFill;
    };

    if (opacityPropIdx.load(std::memory_order_relaxed) == UINT_MAX ||
        fillPropIdx.load(std::memory_order_relaxed) == UINT_MAX) {
        resolveIndices();
    }

    if (applyOnce()) {
        return true;
    }

    opacityPropIdx.store(UINT_MAX, std::memory_order_relaxed);
    fillPropIdx.store(UINT_MAX, std::memory_order_relaxed);
    resolveIndices();
    return applyOnce();
}
