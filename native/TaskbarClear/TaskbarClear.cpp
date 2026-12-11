// TaskbarClear.dll — Clear-only taskbar TAP (based on w11-theming-suite MIT).
// inject-once LoadLibrary -> InitializeXamlDiagnosticsEx -> BackgroundFill transparent.
// No IPC poll thread, no SWCA, no WinEvent hooks.

#include <initguid.h>   // Must come before guids.h to define (not just declare) GUIDs
#include "TaskbarClear.h"
#include "guids.h"
#include <cstring>
#include <cwchar>
#include <climits>
#include <oleauto.h>   // SysAllocString, SysFreeString
#include <shlwapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cstdarg>
#include <share.h>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shell32.lib")

// ── Debug logging (desactive en Release / NDEBUG — zero I/O disque en prod) ──
#ifdef NDEBUG
static void DebugLog(const char*, ...) {}
#else
static FILE* g_logFile = nullptr;

static void DebugLog(const char* fmt, ...)
{
    if (!g_logFile) {
        wchar_t path[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
            return;
        }
        wcscat_s(path, L"\\transparent-taskbar");
        CreateDirectoryW(path, nullptr);
        wcscat_s(path, L"\\TaskbarClear.log");
        g_logFile = _wfsopen(path, L"a+", _SH_DENYNO);
        if (!g_logFile) return;
    }
    va_list args;
    va_start(args, fmt);
    vfprintf(g_logFile, fmt, args);
    va_end(args);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
}
#endif

// ── Globals ──
HMODULE g_hModule = nullptr;
std::atomic<long> g_refCount(0);
IVisualTreeService3* g_pTreeService = nullptr;
IXamlDiagnostics* g_pDiagnostics = nullptr;
// Default to TRANSPARENT — the whole point of injecting this DLL
TaskbarAppearance g_appearance = APPEARANCE_TRANSPARENT;
VisualTreeWatcher* g_pWatcher = nullptr;

// ── Init sync (TranslucentTB-style, hook retire apres IXDE — idle = 0) ──
static HANDLE g_tapReadyEvent = nullptr;
static HHOOK g_callWndHook = nullptr;

static void SignalTapReady()
{
    if (g_tapReadyEvent) {
        SetEvent(g_tapReadyEvent);
    }
}

static void UninstallTapInitHook()
{
    if (g_callWndHook) {
        UnhookWindowsHookEx(g_callWndHook);
        g_callWndHook = nullptr;
    }
}

static LRESULT CALLBACK TapInitCallWndProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code >= 0) {
        SignalTapReady();
    }
    return CallNextHookEx(g_callWndHook, code, wParam, lParam);
}

static bool InstallTapInitHook()
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) {
        return false;
    }

    DWORD tid = GetWindowThreadProcessId(tray, nullptr);
    if (!tid) {
        return false;
    }

    if (!g_tapReadyEvent) {
        g_tapReadyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ResetEvent(g_tapReadyEvent);

    UninstallTapInitHook();
    g_callWndHook = SetWindowsHookExW(WH_CALLWNDPROC, TapInitCallWndProc, g_hModule, tid);
    return g_callWndHook != nullptr;
}

static bool WaitTapReady(DWORD timeoutMs)
{
    if (!g_tapReadyEvent) {
        return false;
    }
    return WaitForSingleObject(g_tapReadyEvent, timeoutMs) == WAIT_OBJECT_0;
}

// ══════════════════════════════════════════════
// Stage 2: Self-injection into XAML Diagnostics
// This runs inside explorer.exe after LoadLibrary injection.
// Dynamically loads Windows.UI.Xaml.dll, resolves InitializeXamlDiagnosticsEx,
// and calls it with our own DLL path and CLSID.
// ══════════════════════════════════════════════
typedef HRESULT(WINAPI* PFN_InitializeXamlDiagnosticsEx)(
    LPCWSTR endPointName,
    DWORD pid,
    LPCWSTR wszDllXamlDiagnostics,
    LPCWSTR wszTAPDllName,
    CLSID tapClsid,
    LPCWSTR wszInitializationData
);

static DWORD WINAPI SelfInjectThread(LPVOID)
{
    DebugLog("=== SelfInjectThread started ===");

    // Get our own DLL path
    wchar_t dllPath[MAX_PATH];
    GetModuleFileNameW(g_hModule, dllPath, MAX_PATH);
    DebugLog("DLL path: %ls", dllPath);

    // Load Windows.UI.Xaml.dll and resolve InitializeXamlDiagnosticsEx
    HMODULE hWux = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!hWux) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    auto pfnIXDE = reinterpret_cast<PFN_InitializeXamlDiagnosticsEx>(
        GetProcAddress(hWux, "InitializeXamlDiagnosticsEx"));
    if (!pfnIXDE) {
        FreeLibrary(hWux);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    DWORD pid = GetCurrentProcessId();
    HRESULT hr = E_FAIL;
    UINT8 attempts = 1;

    // Retry loop: each attempt uses a new thread because IXDE is once-per-thread.
    // Use "VisualDiagConnection{N}" endpoint names (same as TranslucentTB).
    do {
        wchar_t connName[64];
        wsprintfW(connName, L"VisualDiagConnection%d", (int)attempts);

        // Must call IXDE on a fresh thread (it's once-per-thread)
        struct IxdeArgs {
            PFN_InitializeXamlDiagnosticsEx pfn;
            LPCWSTR conn;
            DWORD pid;
            LPCWSTR dllPath;
            HRESULT hr;
        };

        IxdeArgs args;
        args.pfn = pfnIXDE;
        args.conn = connName;
        args.pid = pid;
        args.dllPath = dllPath;
        args.hr = E_FAIL;

        InstallTapInitHook();

        bool tapReady = false;
        HANDLE hThread = CreateThread(nullptr, 0, [](LPVOID param) -> DWORD {
            auto* a = (IxdeArgs*)param;
            a->hr = a->pfn(a->conn, a->pid, nullptr, a->dllPath, CLSID_TaskbarTAPSite, nullptr);
            return 0;
        }, &args, 0, nullptr);

        if (hThread) {
            tapReady = WaitTapReady(35000);
            WaitForSingleObject(hThread, 5000);
            CloseHandle(hThread);
            hr = args.hr;
            if (tapReady && FAILED(hr)) {
                hr = S_OK;
            }
        }

        UninstallTapInitHook();

        if (SUCCEEDED(hr) || tapReady) {
            DebugLog("IXDE succeeded on attempt %d (tapReady=%d)", (int)attempts, tapReady ? 1 : 0);
            hr = S_OK;
            break;
        }

        DebugLog("IXDE attempt %d failed: 0x%08X", (int)attempts, hr);
        ++attempts;
        Sleep(500);
    } while (FAILED(hr) && attempts <= 60);

    if (FAILED(hr)) {
        DebugLog("IXDE FAILED after all attempts. Last HRESULT: 0x%08X", hr);
    }

    if (g_tapReadyEvent) {
        CloseHandle(g_tapReadyEvent);
        g_tapReadyEvent = nullptr;
    }
    FreeLibrary(hWux);

    return hr;
}

// ══════════════════════════════════════════════
// DLL Entry Point
// ══════════════════════════════════════════════
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hInstance;
        DisableThreadLibraryCalls(hInstance);

        // Stage 2: Spawn self-injection thread.
        // This will call InitializeXamlDiagnosticsEx from WITHIN explorer.exe.
        HANDLE hThread = CreateThread(nullptr, 0, SelfInjectThread, nullptr, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        }
    }
    return TRUE;
}

// ══════════════════════════════════════════════
// Exported functions (for IPC/version check)
// ══════════════════════════════════════════════
extern "C" {

HRESULT __stdcall SetTaskbarTransparent()
{
    g_appearance = APPEARANCE_TRANSPARENT;
    if (g_pWatcher) g_pWatcher->ApplyAppearance(g_appearance);
    return S_OK;
}

HRESULT __stdcall SetTaskbarAcrylic()
{
    g_appearance = APPEARANCE_ACRYLIC;
    if (g_pWatcher) g_pWatcher->ApplyAppearance(g_appearance);
    return S_OK;
}

HRESULT __stdcall SetTaskbarDefault()
{
    g_appearance = APPEARANCE_DEFAULT;
    if (g_pWatcher) g_pWatcher->ApplyAppearance(g_appearance);
    return S_OK;
}

int __stdcall GetTaskbarTAPVersion()
{
    return 1;  // v1.0
}

} // extern "C"

// ══════════════════════════════════════════════
// COM: DllGetClassObject + DllCanUnloadNow
// ══════════════════════════════════════════════
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    if (rclsid == CLSID_TaskbarTAPSite) {
        auto* factory = new TaskbarTAPFactory();
        HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow()
{
    return (g_refCount == 0) ? S_OK : S_FALSE;
}

// ══════════════════════════════════════════════
// TaskbarTAPFactory (IClassFactory)
// ══════════════════════════════════════════════
TaskbarTAPFactory::TaskbarTAPFactory() : m_refCount(1) { g_refCount++; }

HRESULT TaskbarTAPFactory::QueryInterface(REFIID riid, void** ppv)
{
    if (riid == IID_IUnknown || riid == IID_IClassFactory) {
        *ppv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG TaskbarTAPFactory::AddRef() { return InterlockedIncrement(&m_refCount); }
ULONG TaskbarTAPFactory::Release()
{
    long ref = InterlockedDecrement(&m_refCount);
    if (ref == 0) { g_refCount--; delete this; }
    return ref;
}

HRESULT TaskbarTAPFactory::CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv)
{
    if (pOuter) return CLASS_E_NOAGGREGATION;
    auto* site = new TaskbarTAPSite();
    HRESULT hr = site->QueryInterface(riid, ppv);
    site->Release();
    return hr;
}

HRESULT TaskbarTAPFactory::LockServer(BOOL fLock)
{
    if (fLock) g_refCount++;
    else g_refCount--;
    return S_OK;
}

// ══════════════════════════════════════════════
// TaskbarTAPSite (IObjectWithSite)
// XAML Diagnostics calls SetSite() with the diagnostics provider.
// We QI for IVisualTreeService3 and IXamlDiagnostics, then start
// watching the visual tree.
// ══════════════════════════════════════════════
TaskbarTAPSite::TaskbarTAPSite() : m_refCount(1), m_pSite(nullptr)
{
    g_refCount++;
}

TaskbarTAPSite::~TaskbarTAPSite()
{
    if (m_pSite) m_pSite->Release();
    g_refCount--;
}

HRESULT TaskbarTAPSite::QueryInterface(REFIID riid, void** ppv)
{
    if (riid == IID_IUnknown || riid == IID_IObjectWithSite) {
        *ppv = static_cast<IObjectWithSite*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG TaskbarTAPSite::AddRef() { return InterlockedIncrement(&m_refCount); }
ULONG TaskbarTAPSite::Release()
{
    long ref = InterlockedDecrement(&m_refCount);
    if (ref == 0) delete this;
    return ref;
}

HRESULT TaskbarTAPSite::SetSite(IUnknown* pUnkSite)
{
    DebugLog("=== SetSite called (pUnkSite=%p) ===", pUnkSite);

    // Release previous site
    if (m_pSite) { m_pSite->Release(); m_pSite = nullptr; }
    if (g_pTreeService) { g_pTreeService->Release(); g_pTreeService = nullptr; }
    if (g_pDiagnostics) { g_pDiagnostics->Release(); g_pDiagnostics = nullptr; }
    if (g_pWatcher) { g_pWatcher->Release(); g_pWatcher = nullptr; }

    if (!pUnkSite) return S_OK;  // Disconnecting

    m_pSite = pUnkSite;
    m_pSite->AddRef();

    // QI for the XAML diagnostics interfaces
    HRESULT hr = pUnkSite->QueryInterface(__uuidof(IXamlDiagnostics),
                                           reinterpret_cast<void**>(&g_pDiagnostics));
    DebugLog("QI IXamlDiagnostics: 0x%08X (ptr=%p)", hr, g_pDiagnostics);
    if (FAILED(hr)) return hr;

    hr = pUnkSite->QueryInterface(__uuidof(IVisualTreeService3),
                                   reinterpret_cast<void**>(&g_pTreeService));
    DebugLog("QI IVisualTreeService3: 0x%08X (ptr=%p)", hr, g_pTreeService);
    if (FAILED(hr)) return hr;

    // Create watcher and subscribe to visual tree changes
    // Run AdviseVisualTreeChange on a new thread to avoid blocking
    g_pWatcher = new VisualTreeWatcher(g_pDiagnostics, g_pTreeService);

    HANDLE hThread = CreateThread(nullptr, 0, [](LPVOID param) -> DWORD {
        auto* watcher = (VisualTreeWatcher*)param;
        HRESULT hr = g_pTreeService->AdviseVisualTreeChange(watcher);
        return hr;
    }, g_pWatcher, 0, nullptr);

    if (hThread) {
        CloseHandle(hThread);
    }

    SignalTapReady();
    return S_OK;
}

HRESULT TaskbarTAPSite::GetSite(REFIID riid, void** ppvSite)
{
    if (!m_pSite) {
        *ppvSite = nullptr;
        return E_FAIL;
    }
    return m_pSite->QueryInterface(riid, ppvSite);
}

// ══════════════════════════════════════════════
// VisualTreeWatcher (IVisualTreeServiceCallback2)
// Watches XAML element creation/mutation to find and modify
// the taskbar background elements.
// ══════════════════════════════════════════════
VisualTreeWatcher::VisualTreeWatcher(IXamlDiagnostics* pDiag, IVisualTreeService3* pService)
    : m_refCount(1), m_pDiag(pDiag), m_pService(pService),
      m_opacityPropIndex(UINT_MAX), m_fillPropIndex(UINT_MAX), m_taskbarCount(0)
{
    g_refCount++;
    if (m_pDiag) m_pDiag->AddRef();
    if (m_pService) m_pService->AddRef();
    memset(m_taskbars, 0, sizeof(m_taskbars));
}

VisualTreeWatcher::~VisualTreeWatcher()
{
    if (m_pDiag) m_pDiag->Release();
    if (m_pService) m_pService->Release();
    g_refCount--;
}

HRESULT VisualTreeWatcher::QueryInterface(REFIID riid, void** ppv)
{
    if (riid == IID_IUnknown ||
        riid == __uuidof(IVisualTreeServiceCallback) ||
        riid == __uuidof(IVisualTreeServiceCallback2)) {
        *ppv = static_cast<IVisualTreeServiceCallback2*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG VisualTreeWatcher::AddRef() { return InterlockedIncrement(&m_refCount); }
ULONG VisualTreeWatcher::Release()
{
    long ref = InterlockedDecrement(&m_refCount);
    if (ref == 0) delete this;
    return ref;
}

// ── OnVisualTreeChange ──
// Called by XAML Diagnostics whenever an element is added/removed/changed.
// We look for Rectangle#BackgroundFill and Rectangle#BackgroundStroke.
HRESULT VisualTreeWatcher::OnVisualTreeChange(
    ParentChildRelation /*relation*/,
    VisualElement element,
    VisualMutationType mutationType)
{
    if (mutationType == Add) {
        if (!element.Name || !element.Type) {
            return S_OK;
        }

        // Zero-allocation fast path: 99.9% of XAML nodes exit on first char compare
        bool isBackgroundFill = (wcscmp(element.Name, L"BackgroundFill") == 0 &&
                                 wcsstr(element.Type, L"Rectangle") != nullptr);
        bool isBackgroundStroke = (!isBackgroundFill &&
                                   wcscmp(element.Name, L"BackgroundStroke") == 0 &&
                                   wcsstr(element.Type, L"Rectangle") != nullptr);

        if (isBackgroundFill || isBackgroundStroke) {
            DebugLog("Found element: name='%ls' type='%ls' handle=%llu",
                element.Name, element.Type, (unsigned long long)element.Handle);

            int slot = -1;
            int freeSlot = -1;
            for (int i = 0; i < m_taskbarCount; i++) {
                if (!m_taskbars[i].active) {
                    if (freeSlot < 0) freeSlot = i;
                    continue;
                }
                if (isBackgroundFill && m_taskbars[i].backgroundFill == 0) {
                    slot = i; break;
                }
                if (isBackgroundStroke && m_taskbars[i].backgroundStroke == 0) {
                    slot = i; break;
                }
            }

            if (slot < 0 && freeSlot >= 0) {
                slot = freeSlot;
                m_taskbars[slot].active = true;
                m_taskbars[slot].backgroundFill = 0;
                m_taskbars[slot].backgroundStroke = 0;
            } else if (slot < 0 && m_taskbarCount < MAX_TASKBARS) {
                slot = m_taskbarCount++;
                m_taskbars[slot].active = true;
                m_taskbars[slot].backgroundFill = 0;
                m_taskbars[slot].backgroundStroke = 0;
            }

            if (slot >= 0) {
                if (isBackgroundFill) {
                    m_taskbars[slot].backgroundFill = element.Handle;
                } else {
                    m_taskbars[slot].backgroundStroke = element.Handle;
                }

                // Apply only to the newly discovered rectangle (avoid re-applying existing slots)
                if (g_appearance != APPEARANCE_DEFAULT) {
                    ApplyToRectangle(element.Handle, g_appearance, isBackgroundStroke);
                }
            }
        }
    }
    else if (mutationType == Remove) {
        for (int i = 0; i < m_taskbarCount; i++) {
            if (!m_taskbars[i].active) continue;
            if (m_taskbars[i].backgroundFill == element.Handle)
                m_taskbars[i].backgroundFill = 0;
            if (m_taskbars[i].backgroundStroke == element.Handle)
                m_taskbars[i].backgroundStroke = 0;

            if (m_taskbars[i].backgroundFill == 0 &&
                m_taskbars[i].backgroundStroke == 0) {
                m_taskbars[i].active = false;
            }
        }
    }

    return S_OK;
}

HRESULT VisualTreeWatcher::OnElementStateChanged(
    InstanceHandle /*element*/,
    VisualElementState /*elementState*/,
    LPCWSTR /*context*/)
{
    return S_OK;
}

// ── ApplyAppearance: direct handle property updates with cached property indices ──

void VisualTreeWatcher::ApplyAppearance(TaskbarAppearance appearance)
{
    DebugLog("ApplyAppearance called: mode=%d taskbarCount=%d", (int)appearance, m_taskbarCount);
    if (!m_pService) { DebugLog("  ERROR: m_pService is null!"); return; }

    for (int i = 0; i < m_taskbarCount; i++) {
        if (!m_taskbars[i].active) continue;

        InstanceHandle bgFill = m_taskbars[i].backgroundFill;
        InstanceHandle bgStroke = m_taskbars[i].backgroundStroke;

        if (bgFill != 0) {
            ApplyToRectangle(bgFill, appearance, false);
        }
        if (bgStroke != 0) {
            ApplyToRectangle(bgStroke, appearance, true);
        }
    }
}

void VisualTreeWatcher::ApplyToRectangle(InstanceHandle handle,
                                          TaskbarAppearance appearance,
                                          bool isStroke)
{
    if (appearance == APPEARANCE_TRANSPARENT ||
        (appearance == APPEARANCE_ACRYLIC && isStroke)) {
        SetRectangleOpacity(handle, 0.0);
    }
    else if (appearance == APPEARANCE_ACRYLIC && !isStroke) {
        SetRectangleOpacity(handle, 0.3);
    }
    else if (appearance == APPEARANCE_DEFAULT) {
        SetRectangleOpacity(handle, 1.0);
    }
}

void VisualTreeWatcher::SetRectangleOpacity(InstanceHandle handle, double opacity)
{
    if (!m_pService || handle == 0) return;

    auto resolveIndices = [&]() {
        unsigned int propCount = 0;
        PropertyChainSource* pSources = nullptr;
        unsigned int srcCount = 0;
        PropertyChainValue* pValues = nullptr;

        HRESULT hr = m_pService->GetPropertyValuesChain(handle, &srcCount, &pSources, &propCount, &pValues);
        DebugLog("  GetPropertyValuesChain: 0x%08X (props=%u, sources=%u)", hr, propCount, srcCount);
        if (FAILED(hr)) return;

        unsigned int fillIdx = UINT_MAX;
        unsigned int opacityIdx = UINT_MAX;

        for (unsigned int p = 0; p < propCount; p++) {
            if (pValues[p].PropertyName) {
                if (fillIdx == UINT_MAX && wcscmp(pValues[p].PropertyName, L"Fill") == 0) {
                    fillIdx = pValues[p].Index;
                } else if (opacityIdx == UINT_MAX && wcscmp(pValues[p].PropertyName, L"Opacity") == 0) {
                    opacityIdx = pValues[p].Index;
                }
                if (fillIdx != UINT_MAX && opacityIdx != UINT_MAX) break;
            }
        }

        if (opacityIdx != UINT_MAX) m_opacityPropIndex = opacityIdx;
        if (fillIdx != UINT_MAX) m_fillPropIndex = fillIdx;

        for (unsigned int p = 0; p < propCount; p++) {
            if (pValues[p].PropertyName) SysFreeString(pValues[p].PropertyName);
            if (pValues[p].Value) SysFreeString(pValues[p].Value);
            if (pValues[p].Type) SysFreeString(pValues[p].Type);
            if (pValues[p].DeclaringType) SysFreeString(pValues[p].DeclaringType);
            if (pValues[p].ValueType) SysFreeString(pValues[p].ValueType);
            if (pValues[p].ItemType) SysFreeString(pValues[p].ItemType);
        }
        CoTaskMemFree(pValues);
        for (unsigned int s = 0; s < srcCount; s++) {
            if (pSources[s].Name) SysFreeString(pSources[s].Name);
            if (pSources[s].TargetType) SysFreeString(pSources[s].TargetType);
        }
        CoTaskMemFree(pSources);
    };

    if (m_opacityPropIndex == UINT_MAX || m_fillPropIndex == UINT_MAX) {
        resolveIndices();
    }

    auto applyWithCurrentIndices = [&]() -> bool {
        bool ok = true;
        if (m_opacityPropIndex != UINT_MAX) {
            const wchar_t* opValStr = (opacity <= 0.0) ? L"0" : ((opacity >= 1.0) ? L"1" : L"0.3");
            InstanceHandle hValue = 0;
            BSTR bstrType = SysAllocString(L"Double");
            BSTR bstrVal = SysAllocString(opValStr);
            HRESULT hr = m_pService->CreateInstance(bstrType, bstrVal, &hValue);
            SysFreeString(bstrType);
            SysFreeString(bstrVal);
            if (SUCCEEDED(hr)) {
                hr = m_pService->SetProperty(handle, hValue, m_opacityPropIndex);
                DebugLog("  SetProperty(opacity, idx=%u) = 0x%08X", m_opacityPropIndex, hr);
                if (FAILED(hr)) ok = false;
            } else {
                ok = false;
            }
        }
        if (m_fillPropIndex != UINT_MAX && opacity < 1.0) {
            InstanceHandle hBrush = 0;
            BSTR bstrType = SysAllocString(L"Windows.UI.Xaml.Media.SolidColorBrush");
            BSTR bstrVal = SysAllocString(L"Transparent");
            HRESULT hr = m_pService->CreateInstance(bstrType, bstrVal, &hBrush);
            SysFreeString(bstrType);
            SysFreeString(bstrVal);
            if (SUCCEEDED(hr)) {
                hr = m_pService->SetProperty(handle, hBrush, m_fillPropIndex);
                DebugLog("  SetProperty(fill, idx=%u) = 0x%08X", m_fillPropIndex, hr);
                if (FAILED(hr)) ok = false;
            } else {
                ok = false;
            }
        }
        return ok;
    };

    if (!applyWithCurrentIndices()) {
        // Fallback: refresh cached indices once in case XAML metadata changed
        m_opacityPropIndex = UINT_MAX;
        m_fillPropIndex = UINT_MAX;
        resolveIndices();
        applyWithCurrentIndices();
    }
}
