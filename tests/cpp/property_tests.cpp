// property_tests.cpp — Deterministic property & invariant tests for TaskbarClear + inject-once.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define TASKBARCLEAR_UNIT_TEST
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

static std::atomic<bool> g_trackAllocs{false};
static std::atomic<size_t> g_allocCount{0};

void* operator new(size_t size)
{
    if (g_trackAllocs.load(std::memory_order_relaxed)) {
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(size == 0 ? 1 : size);
    if (!p) throw std::bad_alloc();
    return p;
}

void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    if (g_trackAllocs.load(std::memory_order_relaxed)) {
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(size == 0 ? 1 : size);
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, size_t) noexcept
{
    std::free(p);
}

void operator delete(void* p, const std::nothrow_t&) noexcept
{
    std::free(p);
}

#include "../../native/TaskbarClear/TaskbarClear.cpp"
#include "../../native/inject-once/InjectCore.h"

struct XorShift64 {
    uint64_t state;
    explicit XorShift64(uint64_t seed) : state(seed ? seed : 1) {}
    uint64_t next()
    {
        uint64_t x = state;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        state = x;
        return x;
    }
    uint32_t range(uint32_t maxExcl)
    {
        return maxExcl ? static_cast<uint32_t>(next() % maxExcl) : 0;
    }
};

#define PROP_ASSERT(cond)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);        \
            std::exit(1);                                                       \
        }                                                                       \
    } while (0)

struct FakeTreeService {
    unsigned int activeFillIdx = 12;
    unsigned int activeOpacityIdx = 7;
    bool failGetChain = false;
    bool failCreate = false;
    bool failSetOnce = false;
    bool staleIndices = false;

    int getChainCalls = 0;
    int setOpacityCalls = 0;
    int setFillCalls = 0;
    InstanceHandle nextHandle = 100;

    HRESULT GetPropertyValuesChain(
        InstanceHandle,
        unsigned int* pSourceCount,
        PropertyChainSource** ppSources,
        unsigned int* pPropCount,
        PropertyChainValue** ppValues)
    {
        ++getChainCalls;
        if (failGetChain) {
            *pSourceCount = 0;
            *ppSources = nullptr;
            *pPropCount = 0;
            *ppValues = nullptr;
            return E_FAIL;
        }

        *pSourceCount = 1;
        *ppSources = static_cast<PropertyChainSource*>(CoTaskMemAlloc(sizeof(PropertyChainSource)));
        std::memset(*ppSources, 0, sizeof(PropertyChainSource));
        (*ppSources)[0].Name = SysAllocString(L"Style");
        (*ppSources)[0].TargetType = SysAllocString(L"Rectangle");

        *pPropCount = 3;
        *ppValues = static_cast<PropertyChainValue*>(CoTaskMemAlloc(sizeof(PropertyChainValue) * 3));
        std::memset(*ppValues, 0, sizeof(PropertyChainValue) * 3);

        (*ppValues)[0].Index = 1;
        (*ppValues)[0].PropertyName = SysAllocString(L"Width");
        (*ppValues)[0].Value = SysAllocString(L"100");

        (*ppValues)[1].Index = activeOpacityIdx;
        (*ppValues)[1].PropertyName = SysAllocString(L"Opacity");
        (*ppValues)[1].Value = SysAllocString(L"1");

        (*ppValues)[2].Index = activeFillIdx;
        (*ppValues)[2].PropertyName = SysAllocString(L"Fill");
        (*ppValues)[2].Value = SysAllocString(L"#FFFFFFFF");

        return S_OK;
    }

    HRESULT CreateInstance(BSTR, BSTR, InstanceHandle* pInstance)
    {
        if (failCreate) {
            *pInstance = 0;
            return E_OUTOFMEMORY;
        }
        *pInstance = nextHandle++;
        return S_OK;
    }

    HRESULT SetProperty(InstanceHandle, InstanceHandle, unsigned int propertyIndex)
    {
        if (staleIndices) {
            staleIndices = false;
            activeOpacityIdx += 3;
            activeFillIdx += 5;
            return E_INVALIDARG;
        }
        if (failSetOnce) {
            failSetOnce = false;
            return E_FAIL;
        }
        if (propertyIndex == activeOpacityIdx) {
            ++setOpacityCalls;
            return S_OK;
        }
        if (propertyIndex == activeFillIdx) {
            ++setFillCalls;
            return S_OK;
        }
        return E_INVALIDARG;
    }
};

static void TestZeroAllocHotPath()
{
    VisualTreeWatcher watcher(nullptr);
    const wchar_t* nonTargets[] = {
        L"RootGrid", L"TaskbarFrame", L"SystemTrayIcon", L"BackgroundFill2", L"Background", L""
    };

    VisualElement el{};
    el.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Shapes.Rectangle");
    el.Handle = 42;

    g_allocCount.store(0, std::memory_order_relaxed);
    g_trackAllocs.store(true, std::memory_order_release);

    for (int i = 0; i < 1000; ++i) {
        el.Name = const_cast<BSTR>(nonTargets[i % 6]);
        PROP_ASSERT(!IsTargetTaskbarRect(el.Name, el.Type));
        PROP_ASSERT(watcher.OnVisualTreeChange(ParentChildRelation{}, el, Add) == S_OK);
        PROP_ASSERT(watcher.OnVisualTreeChange(ParentChildRelation{}, el, Remove) == S_OK);
    }
    el.Name = const_cast<BSTR>(L"BackgroundFill");
    el.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Controls.Grid");
    PROP_ASSERT(!IsTargetTaskbarRect(el.Name, el.Type));
    PROP_ASSERT(watcher.OnVisualTreeChange(ParentChildRelation{}, el, Add) == S_OK);

    el.Name = nullptr;
    PROP_ASSERT(!IsTargetTaskbarRect(el.Name, el.Type));
    PROP_ASSERT(watcher.OnVisualTreeChange(ParentChildRelation{}, el, Add) == S_OK);

    g_trackAllocs.store(false, std::memory_order_release);
    PROP_ASSERT(g_allocCount.load(std::memory_order_relaxed) == 0);

    PROP_ASSERT(IsTargetTaskbarRect(L"BackgroundFill", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(IsTargetTaskbarRect(L"BackgroundStroke", L"Windows.UI.Xaml.Shapes.Rectangle"));
}

static void TestApplyClearFuzz()
{
    XorShift64 rng(0x123456789ABCDEF0ULL);

    for (int trial = 0; trial < 200; ++trial) {
        FakeTreeService svc;
        svc.activeOpacityIdx = 1 + rng.range(50);
        svc.activeFillIdx = 60 + rng.range(50);
        std::atomic<unsigned int> opIdx(UINT_MAX);
        std::atomic<unsigned int> flIdx(UINT_MAX);

        // Cold apply resolves once and sets both properties
        PROP_ASSERT(ApplyClearToRectangle(&svc, static_cast<InstanceHandle>(1000 + trial), opIdx, flIdx));
        PROP_ASSERT(svc.getChainCalls == 1);
        PROP_ASSERT(svc.setOpacityCalls == 1);
        PROP_ASSERT(svc.setFillCalls == 1);

        // Warm apply uses cached indices: 0 GetPropertyValuesChain calls
        PROP_ASSERT(ApplyClearToRectangle(&svc, static_cast<InstanceHandle>(2000 + trial), opIdx, flIdx));
        PROP_ASSERT(svc.getChainCalls == 1);
        PROP_ASSERT(svc.setOpacityCalls == 2);
        PROP_ASSERT(svc.setFillCalls == 2);

        // Stale indices automatically invalidate, re-resolve once, and recover
        svc.staleIndices = true;
        PROP_ASSERT(ApplyClearToRectangle(&svc, static_cast<InstanceHandle>(3000 + trial), opIdx, flIdx));
        PROP_ASSERT(svc.getChainCalls == 2);
        PROP_ASSERT(opIdx.load() == svc.activeOpacityIdx);
        PROP_ASSERT(flIdx.load() == svc.activeFillIdx);
    }

    // Null & failure safety
    FakeTreeService failSvc;
    failSvc.failGetChain = true;
    std::atomic<unsigned int> opIdx(UINT_MAX);
    std::atomic<unsigned int> flIdx(UINT_MAX);
    PROP_ASSERT(!ApplyClearToRectangle<FakeTreeService>(nullptr, 1, opIdx, flIdx));
    PROP_ASSERT(!ApplyClearToRectangle(&failSvc, 0, opIdx, flIdx));
    PROP_ASSERT(!ApplyClearToRectangle(&failSvc, 1, opIdx, flIdx));
}

static void TestComNullAndLifetimeInvariants()
{
    PROP_ASSERT(g_refCount.load() == 0);
    PROP_ASSERT(DllCanUnloadNow() == S_OK);
    PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, nullptr) == E_POINTER);

    IClassFactory* factory = nullptr;
    PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, reinterpret_cast<void**>(&factory)) == S_OK);
    PROP_ASSERT(factory != nullptr);
    PROP_ASSERT(DllCanUnloadNow() == S_FALSE);
    PROP_ASSERT(factory->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(factory->CreateInstance(nullptr, IID_IUnknown, nullptr) == E_POINTER);

    IUnknown* dummyOuter = reinterpret_cast<IUnknown*>(factory);
    IUnknown* outObj = nullptr;
    PROP_ASSERT(factory->CreateInstance(dummyOuter, IID_IUnknown, reinterpret_cast<void**>(&outObj)) == CLASS_E_NOAGGREGATION);

    IObjectWithSite* site = nullptr;
    PROP_ASSERT(factory->CreateInstance(nullptr, IID_IObjectWithSite, reinterpret_cast<void**>(&site)) == S_OK);
    PROP_ASSERT(site != nullptr);
    PROP_ASSERT(site->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(site->GetSite(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(site->GetSite(IID_IUnknown, reinterpret_cast<void**>(&outObj)) == E_FAIL);
    PROP_ASSERT(site->SetSite(nullptr) == S_OK);

    VisualTreeWatcher* watcher = new VisualTreeWatcher(nullptr);
    PROP_ASSERT(watcher->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    watcher->Release();

    site->Release();
    factory->Release();
    PROP_ASSERT(g_refCount.load() == 0);
    PROP_ASSERT(DllCanUnloadNow() == S_OK);
}

static void TestInjectCoreProperties()
{
    // Trusted DLL path validation
    PROP_ASSERT(ValidateTrustedDllPath(L"\\\\?\\C:\\repo\\bin\\", L"\\\\?\\C:\\repo\\bin\\TaskbarClear.dll", true));
    PROP_ASSERT(ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\BIN\\taskbarclear.DLL", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\bin-evil\\TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\bin\\Other.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\bin\\TaskbarClear.dll", false));

    // Module leaf matching
    PROP_ASSERT(IsTaskbarClearModulePath(L"C:\\dir\\taskbarclear.dll"));
    PROP_ASSERT(!IsTaskbarClearModulePath(L"C:\\dir\\NotTaskbarClear.dll"));
    PROP_ASSERT(!IsTaskbarClearModulePath(nullptr));

    // Backoff monotonicity and cap
    uint32_t prev = 0;
    for (int a = 0; a < 20; ++a) {
        uint32_t d = ComputeBackoffDelayMs(a);
        PROP_ASSERT(d >= 50 && d <= 500);
        PROP_ASSERT(d >= prev);
        prev = d;
    }

    // Retry loop properties
    XorShift64 rng(0xCAFEBABEULL);
    for (int trial = 0; trial < 200; ++trial) {
        int maxAtt = 1 + static_cast<int>(rng.range(6));
        int delay = static_cast<int>(rng.range(5));
        std::vector<int> seq(static_cast<size_t>(maxAtt));
        int firstZero = -1;
        for (int i = 0; i < maxAtt; ++i) {
            seq[i] = (rng.range(3) == 0) ? 0 : static_cast<int>(1 + rng.range(10));
            if (seq[i] == 0 && firstZero < 0) {
                firstZero = i;
            }
        }
        int calls = 0;
        int sleeps = 0;
        int rc = RunRetryLoop(
            maxAtt,
            delay,
            [&](int attempt) -> int {
                ++calls;
                return seq[static_cast<size_t>(attempt - 1)];
            },
            [&](int s) {
                PROP_ASSERT(s == delay);
                ++sleeps;
            });

        int expectedCalls = (firstZero >= 0) ? (firstZero + 1) : maxAtt;
        int expectedRc = (firstZero >= 0) ? 0 : seq[static_cast<size_t>(maxAtt - 1)];
        PROP_ASSERT(calls == expectedCalls);
        PROP_ASSERT(sleeps == expectedCalls - 1);
        PROP_ASSERT(rc == expectedRc);
    }

    // Log rotation boundedness + newest line retention
    std::string log;
    for (int i = 0; i < 400; ++i) {
        char buf[64];
        _snprintf_s(buf, _TRUNCATE, "line-%04d-payload-xxxxxxxxxxxxxxxx\n", i);
        log += buf;
    }
    std::string rotated = RotateLogContent(log, 2048, 20);
    PROP_ASSERT(rotated.size() <= 2048);
    PROP_ASSERT(rotated.find("line-0399-") != std::string::npos);
    PROP_ASSERT(rotated.find("line-0000-") == std::string::npos);
}

int main()
{
    TestZeroAllocHotPath();
    TestApplyClearFuzz();
    TestComNullAndLifetimeInvariants();
    TestInjectCoreProperties();
    std::printf("ALL C++ PROPERTY TESTS PASSED\n");
    return 0;
}
