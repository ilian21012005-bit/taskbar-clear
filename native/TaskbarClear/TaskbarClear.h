// TaskbarClear.h — Minimal Clear-only Taskbar Appearance Plugin (TAP)
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <ocidl.h>
#include <unknwn.h>
#include <xamlOM.h>
#include <atomic>

class TaskbarTAPSite;
class VisualTreeWatcher;

extern HMODULE g_hModule;
extern std::atomic<long> g_refCount;

class VisualTreeWatcher : public IVisualTreeServiceCallback2 {
public:
    explicit VisualTreeWatcher(IVisualTreeService3* pService);
    virtual ~VisualTreeWatcher();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(
        ParentChildRelation relation,
        VisualElement element,
        VisualMutationType mutationType) override;

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(
        InstanceHandle element,
        VisualElementState elementState,
        LPCWSTR context) override;

private:
    std::atomic<long> m_refCount;
    IVisualTreeService3* m_pService;
    std::atomic<unsigned int> m_opacityPropIndex;
    std::atomic<unsigned int> m_fillPropIndex;
};

class TaskbarTAPSite : public IObjectWithSite {
public:
    TaskbarTAPSite();
    virtual ~TaskbarTAPSite();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* pUnkSite) override;
    HRESULT STDMETHODCALLTYPE GetSite(REFIID riid, void** ppvSite) override;

private:
    std::atomic<long> m_refCount;
    SRWLOCK m_lock;
    IUnknown* m_pSite;
    IVisualTreeService3* m_pTreeService;
    VisualTreeWatcher* m_pWatcher;
};

class TaskbarTAPFactory : public IClassFactory {
public:
    TaskbarTAPFactory();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv) override;
    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override;

private:
    std::atomic<long> m_refCount;
};
