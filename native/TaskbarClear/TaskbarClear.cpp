// TaskbarClear.cpp — Clear-only taskbar TAP for Windows 11.
// Zero-alloc XAML watcher, zero disk I/O in Release, thread-safe COM lifetime.

#include <initguid.h>
#include "TaskbarClear.h"
#include "guids.h"
#include "TaskbarClearCore.h"
#include <cwchar>
#include <new>

#ifdef NDEBUG
#define DebugLog(...) ((void)0)
#else
#include <shlobj.h>
#include <cstdio>
#include <cstdarg>
#include <share.h>
#pragma comment(lib, "shell32.lib")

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

HMODULE g_hModule = nullptr;
std::atomic<long> g_refCount(0);

static SRWLOCK g_tapEventLock = SRWLOCK_INIT;
static HANDLE g_tapReadyEvent = nullptr;

static void SignalTapReady()
{
    AcquireSRWLockShared(&g_tapEventLock);
    if (g_tapReadyEvent) {
        SetEvent(g_tapReadyEvent);
    }
    ReleaseSRWLockShared(&g_tapEventLock);
}

#ifndef TASKBARCLEAR_UNIT_TEST

static HANDLE g_loadedMarkerEvent = nullptr;

static HANDLE EnsureTapReadyEvent()
{
    AcquireSRWLockExclusive(&g_tapEventLock);
    if (!g_tapReadyEvent) {
        g_tapReadyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    HANDLE h = g_tapReadyEvent;
    ReleaseSRWLockExclusive(&g_tapEventLock);
    return h;
}

static void ResetTapReady()
{
    AcquireSRWLockShared(&g_tapEventLock);
    if (g_tapReadyEvent) {
        ResetEvent(g_tapReadyEvent);
    }
    ReleaseSRWLockShared(&g_tapEventLock);
}

typedef HRESULT(WINAPI* PFN_InitializeXamlDiagnosticsEx)(
    LPCWSTR endPointName,
    DWORD pid,
    LPCWSTR wszDllXamlDiagnostics,
    LPCWSTR wszTAPDllName,
    CLSID tapClsid,
    LPCWSTR wszInitializationData
);

struct IxdeAttemptCtx {
    std::atomic<long> refs;
    PFN_InitializeXamlDiagnosticsEx pfn;
    wchar_t conn[64];
    DWORD pid;
    wchar_t dllPath[MAX_PATH];
    std::atomic<HRESULT> hr;

    IxdeAttemptCtx(
        PFN_InitializeXamlDiagnosticsEx fn,
        const wchar_t* endpoint,
        DWORD processId,
        const wchar_t* path)
        : refs(2), pfn(fn), pid(processId), hr(E_FAIL)
    {
        wcscpy_s(conn, endpoint);
        wcscpy_s(dllPath, path);
    }

    void Release()
    {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }
};

static DWORD WINAPI IxdeWorkerProc(LPVOID param)
{
    auto* ctx = static_cast<IxdeAttemptCtx*>(param);
    HRESULT hr = ctx->pfn(ctx->conn, ctx->pid, nullptr, ctx->dllPath, CLSID_TaskbarTAPSite, nullptr);
    ctx->hr.store(hr, std::memory_order_release);
    ctx->Release();
    return 0;
}

static DWORD WINAPI SelfInjectThread(LPVOID)
{
    struct RefGuard {
        std::atomic<long>& count;
        explicit RefGuard(std::atomic<long>& c) : count(c) { ++count; }
        ~RefGuard() { --count; }
    } guard(g_refCount);

    DebugLog("=== SelfInjectThread started ===");

    DWORD pid = GetCurrentProcessId();
    if (!g_loadedMarkerEvent) {
        wchar_t markerName[64];
        swprintf_s(markerName, L"Local\\TaskbarClear_Loaded_%lu", static_cast<unsigned long>(pid));
        g_loadedMarkerEvent = CreateEventW(nullptr, TRUE, TRUE, markerName);
    }

    wchar_t dllPath[MAX_PATH];
    DWORD len = GetModuleFileNameW(g_hModule, dllPath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return static_cast<DWORD>(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    }

    HMODULE hWux = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!hWux) {
        return static_cast<DWORD>(HRESULT_FROM_WIN32(GetLastError()));
    }

    auto pfnIXDE = reinterpret_cast<PFN_InitializeXamlDiagnosticsEx>(
        GetProcAddress(hWux, "InitializeXamlDiagnosticsEx"));
    if (!pfnIXDE) {
        DWORD err = GetLastError();
        FreeLibrary(hWux);
        return static_cast<DWORD>(HRESULT_FROM_WIN32(err));
    }

    HANDLE readyEvent = EnsureTapReadyEvent();
    HRESULT hr = E_FAIL;

    for (unsigned int attempt = 1; attempt <= 60; ++attempt) {
        wchar_t connName[64];
        swprintf_s(connName, L"VisualDiagConnection%u", attempt);

        ResetTapReady();

        auto* ctx = new (std::nothrow) IxdeAttemptCtx(pfnIXDE, connName, pid, dllPath);
        if (!ctx) {
            hr = E_OUTOFMEMORY;
            break;
        }

        HANDLE hThread = CreateThread(nullptr, 0, IxdeWorkerProc, ctx, 0, nullptr);
        if (!hThread) {
            hr = HRESULT_FROM_WIN32(GetLastError());
            ctx->Release();
            ctx->Release();
            Sleep(500);
            continue;
        }

        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (tray) {
            PostMessageW(tray, WM_NULL, 0, 0);
        }

        bool siteReady = false;
        if (readyEvent) {
            HANDLE waits[2] = { readyEvent, hThread };
            DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, 35000);
            if (waitRes == WAIT_OBJECT_0) {
                siteReady = true;
                hr = S_OK;
            } else if (waitRes == WAIT_OBJECT_0 + 1) {
                if (WaitForSingleObject(readyEvent, 500) == WAIT_OBJECT_0) {
                    siteReady = true;
                    hr = S_OK;
                } else {
                    hr = ctx->hr.load(std::memory_order_acquire);
                }
            } else {
                hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            }
        } else {
            if (WaitForSingleObject(hThread, 35000) == WAIT_OBJECT_0) {
                hr = ctx->hr.load(std::memory_order_acquire);
            } else {
                hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            }
        }

        CloseHandle(hThread);
        ctx->Release();

        if (siteReady || SUCCEEDED(hr)) {
            DebugLog("IXDE succeeded on attempt %u (siteReady=%d)", attempt, siteReady ? 1 : 0);
            hr = S_OK;
            break;
        }

        DebugLog("IXDE attempt %u failed: 0x%08X", attempt, hr);
        Sleep(500);
    }

    FreeLibrary(hWux);
    return static_cast<DWORD>(hr);
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hInstance;
        DisableThreadLibraryCalls(hInstance);

        HANDLE hThread = CreateThread(nullptr, 0, SelfInjectThread, nullptr, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        }
    }
    return TRUE;
}

#endif // TASKBARCLEAR_UNIT_TEST

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    *ppv = nullptr;
    if (rclsid == CLSID_TaskbarTAPSite) {
        auto* factory = new (std::nothrow) TaskbarTAPFactory();
        if (!factory) {
            return E_OUTOFMEMORY;
        }
        HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow()
{
    return (g_refCount.load(std::memory_order_acquire) == 0) ? S_OK : S_FALSE;
}

TaskbarTAPFactory::TaskbarTAPFactory() : m_refCount(1)
{
    ++g_refCount;
}

HRESULT TaskbarTAPFactory::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == IID_IClassFactory) {
        *ppv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG TaskbarTAPFactory::AddRef()
{
    return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
}

ULONG TaskbarTAPFactory::Release()
{
    long ref = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (ref == 0) {
        --g_refCount;
        delete this;
    }
    return static_cast<ULONG>(ref);
}

HRESULT TaskbarTAPFactory::CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    *ppv = nullptr;
    if (pOuter) {
        return CLASS_E_NOAGGREGATION;
    }
    auto* site = new (std::nothrow) TaskbarTAPSite();
    if (!site) {
        return E_OUTOFMEMORY;
    }
    HRESULT hr = site->QueryInterface(riid, ppv);
    site->Release();
    return hr;
}

HRESULT TaskbarTAPFactory::LockServer(BOOL fLock)
{
    if (fLock) {
        ++g_refCount;
    } else {
        --g_refCount;
    }
    return S_OK;
}

TaskbarTAPSite::TaskbarTAPSite()
    : m_refCount(1),
      m_lock(SRWLOCK_INIT),
      m_pSite(nullptr),
      m_pTreeService(nullptr),
      m_pWatcher(nullptr)
{
    ++g_refCount;
}

TaskbarTAPSite::~TaskbarTAPSite()
{
    if (m_pWatcher) m_pWatcher->Release();
    if (m_pTreeService) m_pTreeService->Release();
    if (m_pSite) m_pSite->Release();
    --g_refCount;
}

HRESULT TaskbarTAPSite::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == IID_IObjectWithSite) {
        *ppv = static_cast<IObjectWithSite*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG TaskbarTAPSite::AddRef()
{
    return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
}

ULONG TaskbarTAPSite::Release()
{
    long ref = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (ref == 0) {
        delete this;
    }
    return static_cast<ULONG>(ref);
}

struct AdviseArgs {
    IVisualTreeService3* service;
    VisualTreeWatcher* watcher;
};

static DWORD WINAPI AdviseVisualTreeThreadProc(LPVOID param)
{
    auto* args = static_cast<AdviseArgs*>(param);
    args->service->AdviseVisualTreeChange(args->watcher);
    args->watcher->Release();
    args->service->Release();
    delete args;
    --g_refCount;
    return 0;
}

HRESULT TaskbarTAPSite::SetSite(IUnknown* pUnkSite)
{
    DebugLog("=== SetSite called (pUnkSite=%p) ===", pUnkSite);

    IUnknown* oldSite = nullptr;
    IVisualTreeService3* oldService = nullptr;
    VisualTreeWatcher* oldWatcher = nullptr;

    AcquireSRWLockExclusive(&m_lock);
    oldSite = m_pSite;
    oldService = m_pTreeService;
    oldWatcher = m_pWatcher;
    m_pSite = nullptr;
    m_pTreeService = nullptr;
    m_pWatcher = nullptr;
    ReleaseSRWLockExclusive(&m_lock);

    if (oldWatcher) oldWatcher->Release();
    if (oldService) oldService->Release();
    if (oldSite) oldSite->Release();

    if (!pUnkSite) {
        return S_OK;
    }

    IVisualTreeService3* pService = nullptr;
    HRESULT hr = pUnkSite->QueryInterface(
        __uuidof(IVisualTreeService3),
        reinterpret_cast<void**>(&pService));
    DebugLog("QI IVisualTreeService3: 0x%08X (ptr=%p)", hr, pService);
    if (FAILED(hr) || !pService) {
        return FAILED(hr) ? hr : E_NOINTERFACE;
    }

    auto* pWatcher = new (std::nothrow) VisualTreeWatcher(pService);
    if (!pWatcher) {
        pService->Release();
        return E_OUTOFMEMORY;
    }

    AcquireSRWLockExclusive(&m_lock);
    oldSite = m_pSite;
    oldService = m_pTreeService;
    oldWatcher = m_pWatcher;
    m_pSite = pUnkSite;
    m_pSite->AddRef();
    m_pTreeService = pService;
    m_pWatcher = pWatcher;
    ReleaseSRWLockExclusive(&m_lock);

    if (oldWatcher) oldWatcher->Release();
    if (oldService) oldService->Release();
    if (oldSite) oldSite->Release();

    auto* advise = new (std::nothrow) AdviseArgs{ pService, pWatcher };
    if (advise) {
        pService->AddRef();
        pWatcher->AddRef();
        ++g_refCount;
        HANDLE hThread = CreateThread(nullptr, 0, AdviseVisualTreeThreadProc, advise, 0, nullptr);
        if (hThread) {
            CloseHandle(hThread);
        } else {
            --g_refCount;
            pWatcher->Release();
            pService->Release();
            delete advise;
        }
    }

    SignalTapReady();
    return S_OK;
}

HRESULT TaskbarTAPSite::GetSite(REFIID riid, void** ppvSite)
{
    if (!ppvSite) {
        return E_POINTER;
    }
    *ppvSite = nullptr;

    AcquireSRWLockShared(&m_lock);
    IUnknown* site = m_pSite;
    if (site) {
        site->AddRef();
    }
    ReleaseSRWLockShared(&m_lock);

    if (!site) {
        return E_FAIL;
    }
    HRESULT hr = site->QueryInterface(riid, ppvSite);
    site->Release();
    return hr;
}

VisualTreeWatcher::VisualTreeWatcher(IVisualTreeService3* pService)
    : m_refCount(1),
      m_pService(pService),
      m_opacityPropIndex(UINT_MAX),
      m_fillPropIndex(UINT_MAX)
{
    ++g_refCount;
    if (m_pService) {
        m_pService->AddRef();
    }
}

VisualTreeWatcher::~VisualTreeWatcher()
{
    if (m_pService) {
        m_pService->Release();
    }
    --g_refCount;
}

HRESULT VisualTreeWatcher::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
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

ULONG VisualTreeWatcher::AddRef()
{
    return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
}

ULONG VisualTreeWatcher::Release()
{
    long ref = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (ref == 0) {
        delete this;
    }
    return static_cast<ULONG>(ref);
}

HRESULT VisualTreeWatcher::OnVisualTreeChange(
    ParentChildRelation,
    VisualElement element,
    VisualMutationType mutationType)
{
    if (mutationType == Add && IsTargetTaskbarRect(element.Name, element.Type)) {
        DebugLog("Found element: name='%ls' type='%ls' handle=%llu",
            element.Name, element.Type, static_cast<unsigned long long>(element.Handle));
        ApplyClearToRectangle(m_pService, element.Handle, m_opacityPropIndex, m_fillPropIndex);
    }
    return S_OK;
}

HRESULT VisualTreeWatcher::OnElementStateChanged(
    InstanceHandle,
    VisualElementState,
    LPCWSTR)
{
    return S_OK;
}
