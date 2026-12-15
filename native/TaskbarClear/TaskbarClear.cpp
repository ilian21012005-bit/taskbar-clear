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

static SRWLOCK g_logLock = SRWLOCK_INIT;
static FILE* g_logFile = nullptr;

static void DebugLog(const char* fmt, ...)
{
    AcquireSRWLockExclusive(&g_logLock);
    if (!g_logFile) {
        wchar_t path[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
            ReleaseSRWLockExclusive(&g_logLock);
            return;
        }
        wcscat_s(path, L"\\transparent-taskbar");
        CreateDirectoryW(path, nullptr);
        wcscat_s(path, L"\\TaskbarClear.log");
        g_logFile = _wfsopen(path, L"a+", _SH_DENYNO);
        if (!g_logFile) {
            ReleaseSRWLockExclusive(&g_logLock);
            return;
        }
    }
    va_list args;
    va_start(args, fmt);
    vfprintf(g_logFile, fmt, args);
    va_end(args);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
    ReleaseSRWLockExclusive(&g_logLock);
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
static std::atomic<bool> g_selfInjectStarted(false);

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

static void CloseTapReadyEvent()
{
    AcquireSRWLockExclusive(&g_tapEventLock);
    HANDLE h = g_tapReadyEvent;
    g_tapReadyEvent = nullptr;
    ReleaseSRWLockExclusive(&g_tapEventLock);
    if (h) {
        CloseHandle(h);
    }
}

static void CloseLoadedMarkerEvent()
{
    AcquireSRWLockExclusive(&g_tapEventLock);
    HANDLE h = g_loadedMarkerEvent;
    g_loadedMarkerEvent = nullptr;
    ReleaseSRWLockExclusive(&g_tapEventLock);
    if (h) {
        CloseHandle(h);
    }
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
    HMODULE hWux;
    wchar_t conn[64];
    DWORD pid;
    wchar_t dllPath[MAX_PATH];
    std::atomic<HRESULT> hr;

    IxdeAttemptCtx(
        PFN_InitializeXamlDiagnosticsEx fn,
        HMODULE moduleRef,
        const wchar_t* endpoint,
        DWORD processId,
        const wchar_t* path)
        : refs(2), pfn(fn), hWux(moduleRef), pid(processId), hr(E_FAIL)
    {
        wcscpy_s(conn, endpoint);
        wcscpy_s(dllPath, path);
    }

    ~IxdeAttemptCtx()
    {
        if (hWux) {
            FreeLibrary(hWux);
            hWux = nullptr;
        }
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
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hr = ctx->pfn(ctx->conn, ctx->pid, nullptr, ctx->dllPath, CLSID_TaskbarTAPSite, nullptr);
    ctx->hr.store(hr, std::memory_order_release);
    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
    ctx->Release();
    --g_refCount;
    return 0;
}

static DWORD WINAPI SelfInjectThread(LPVOID)
{
    struct RefGuard {
        std::atomic<long>& count;
        explicit RefGuard(std::atomic<long>& c) : count(c) {}
        ~RefGuard() { --count; }
    } guard(g_refCount);

    struct TapReadyEventGuard {
        ~TapReadyEventGuard() { CloseTapReadyEvent(); }
    } tapReadyGuard;

    DebugLog("=== SelfInjectThread started ===");

    DWORD pid = GetCurrentProcessId();
    AcquireSRWLockExclusive(&g_tapEventLock);
    if (!g_loadedMarkerEvent) {
        wchar_t markerName[64];
        if (FormatPrefixUIntW(
                markerName,
                sizeof(markerName) / sizeof(markerName[0]),
                L"Local\\TaskbarClear_Loaded_",
                static_cast<unsigned long>(pid))) {
            g_loadedMarkerEvent = CreateEventW(nullptr, TRUE, TRUE, markerName);
        }
    }
    ReleaseSRWLockExclusive(&g_tapEventLock);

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
    ULONGLONG startMs = GetTickCount64();
    unsigned int consecutiveTimeouts = 0;

    for (unsigned int attempt = 1;; ++attempt) {
        wchar_t connName[64];
        if (!FormatPrefixUIntW(
                connName,
                sizeof(connName) / sizeof(connName[0]),
                L"VisualDiagConnection",
                static_cast<unsigned long>(attempt))) {
            hr = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            break;
        }

        ResetTapReady();

        HMODULE workerWux = nullptr;
        if (!GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(pfnIXDE),
                &workerWux)) {
            workerWux = nullptr;
        }

        auto* ctx = new (std::nothrow) IxdeAttemptCtx(pfnIXDE, workerWux, connName, pid, dllPath);
        if (!ctx) {
            if (workerWux) {
                FreeLibrary(workerWux);
            }
            hr = E_OUTOFMEMORY;
            break;
        }

        ++g_refCount;
        HANDLE hThread = CreateThread(nullptr, 0, IxdeWorkerProc, ctx, 0, nullptr);
        if (!hThread) {
            --g_refCount;
            hr = HRESULT_FROM_WIN32(GetLastError());
            ctx->Release();
            ctx->Release();
            if (!ShouldContinueIxdeRetries(attempt, consecutiveTimeouts, GetTickCount64() - startMs)) {
                break;
            }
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
            DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, 15000);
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
            if (WaitForSingleObject(hThread, 15000) == WAIT_OBJECT_0) {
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

        if (hr == HRESULT_FROM_WIN32(WAIT_TIMEOUT)) {
            ++consecutiveTimeouts;
        } else {
            consecutiveTimeouts = 0;
        }

        DebugLog("IXDE attempt %u failed: 0x%08X", attempt, hr);
        if (!ShouldContinueIxdeRetries(attempt, consecutiveTimeouts, GetTickCount64() - startMs)) {
            break;
        }
        Sleep(500);
    }

    FreeLibrary(hWux);
    return static_cast<DWORD>(hr);
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD reason, LPVOID lpvReserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hInstance;
        DisableThreadLibraryCalls(hInstance);

        if (!g_selfInjectStarted.exchange(true, std::memory_order_acq_rel)) {
            ++g_refCount;
            HANDLE hThread = CreateThread(nullptr, 0, SelfInjectThread, nullptr, 0, nullptr);
            if (hThread) {
                CloseHandle(hThread);
            } else {
                --g_refCount;
                g_selfInjectStarted.store(false, std::memory_order_release);
            }
        }
    } else if (reason == DLL_PROCESS_DETACH && lpvReserved == nullptr) {
        CloseTapReadyEvent();
        CloseLoadedMarkerEvent();
    }
    return TRUE;
}

#endif // TASKBARCLEAR_UNIT_TEST

_Check_return_
STDAPI DllGetClassObject(_In_ REFCLSID rclsid, _In_ REFIID riid, _Outptr_ LPVOID FAR* ppv)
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

static std::atomic<long> g_serverLocks(0);

__control_entrypoint(DllExport)
STDAPI DllCanUnloadNow(void)
{
    return (g_refCount.load(std::memory_order_acquire) <= 0) ? S_OK : S_FALSE;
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
        g_serverLocks.fetch_add(1, std::memory_order_acq_rel);
        ++g_refCount;
    } else {
        long cur = g_serverLocks.load(std::memory_order_acquire);
        while (cur > 0 &&
               !g_serverLocks.compare_exchange_weak(
                   cur, cur - 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
        }
        if (cur > 0) {
            --g_refCount;
        }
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
    if (m_pWatcher) {
        m_pWatcher->Detach();
        m_pWatcher->Release();
    }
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
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    args->watcher->AdviseIfActive(args->service);
    args->watcher->Release();
    args->service->Release();
    delete args;
    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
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

    if (oldWatcher) {
        oldWatcher->Detach();
        oldWatcher->Release();
    }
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

    if (oldWatcher) {
        oldWatcher->Detach();
        oldWatcher->Release();
    }
    if (oldService) oldService->Release();
    if (oldSite) oldSite->Release();

    auto* advise = new (std::nothrow) AdviseArgs();
    if (advise) {
        advise->service = pService;
        advise->watcher = pWatcher;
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
      m_fillPropIndex(UINT_MAX),
      m_state(StateIdle)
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

void VisualTreeWatcher::AdviseIfActive(IVisualTreeService3* pService)
{
    if (!pService || m_state.load(std::memory_order_acquire) == StateDetached) {
        return;
    }
    HRESULT hr = pService->AdviseVisualTreeChange(this);
    if (SUCCEEDED(hr)) {
        int expected = StateIdle;
        if (!m_state.compare_exchange_strong(
                expected,
                StateAdvised,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            pService->UnadviseVisualTreeChange(this);
        }
    }
}

void VisualTreeWatcher::Detach()
{
    int prev = m_state.exchange(StateDetached, std::memory_order_acq_rel);
    if (prev == StateAdvised && m_pService != nullptr) {
        m_pService->UnadviseVisualTreeChange(this);
    }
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
    if (m_state.load(std::memory_order_acquire) == StateDetached) {
        return S_OK;
    }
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
