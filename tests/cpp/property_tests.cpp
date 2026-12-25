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
#include <climits>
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
    bool omitFill = false;
    bool omitOpacity = false;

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
        (*ppValues)[1].PropertyName = SysAllocString(omitOpacity ? L"Width2" : L"Opacity");
        (*ppValues)[1].Value = SysAllocString(L"1");

        (*ppValues)[2].Index = activeFillIdx;
        (*ppValues)[2].PropertyName = SysAllocString(omitFill ? L"Height" : L"Fill");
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

    const wchar_t* edgeNames[] = {
        L"B", L"Background", L"BackgroundFill2", L"BackgroundStroke2", L"BackgroundF", L""
    };
    el.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Shapes.Rectangle");
    for (const wchar_t* edge : edgeNames) {
        el.Name = const_cast<BSTR>(edge);
        PROP_ASSERT(!IsTargetTaskbarRect(el.Name, el.Type));
        PROP_ASSERT(watcher.OnVisualTreeChange(ParentChildRelation{}, el, Add) == S_OK);
    }

    g_trackAllocs.store(false, std::memory_order_release);
    PROP_ASSERT(g_allocCount.load(std::memory_order_relaxed) == 0);

    PROP_ASSERT(IsTargetTaskbarRect(L"BackgroundFill", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(IsTargetTaskbarRect(L"BackgroundStroke", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(IsTargetTaskbarRect(L"BackgroundStroke", L"Rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(nullptr, L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(L"BackgroundFill", nullptr));
    PROP_ASSERT(!IsTargetTaskbarRect(nullptr, nullptr));
    PROP_ASSERT(!IsTargetTaskbarRect(L"backgroundFill", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(L"Backgroundfill", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(L"BackgroundFill", L"Windows.UI.Xaml.Shapes.rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(L"BackgroundStroke2", L"Windows.UI.Xaml.Shapes.Rectangle"));
    PROP_ASSERT(!IsTargetTaskbarRect(L"BackgroundFillExtra", L"Windows.UI.Xaml.Shapes.Rectangle"));
}

static void TestFormatPrefixUIntW()
{
    wchar_t buf[64];

    g_allocCount.store(0, std::memory_order_relaxed);
    g_trackAllocs.store(true, std::memory_order_release);

    PROP_ASSERT(FormatPrefixUIntW(buf, sizeof(buf) / sizeof(buf[0]), L"VisualDiagConnection", 0));
    PROP_ASSERT(wcscmp(buf, L"VisualDiagConnection0") == 0);

    PROP_ASSERT(FormatPrefixUIntW(buf, sizeof(buf) / sizeof(buf[0]), L"VisualDiagConnection", 1));
    PROP_ASSERT(wcscmp(buf, L"VisualDiagConnection1") == 0);

    PROP_ASSERT(FormatPrefixUIntW(buf, sizeof(buf) / sizeof(buf[0]), L"Local\\TaskbarClear_Loaded_", 42));
    PROP_ASSERT(wcscmp(buf, L"Local\\TaskbarClear_Loaded_42") == 0);

    PROP_ASSERT(FormatPrefixUIntW(buf, sizeof(buf) / sizeof(buf[0]), L"P", 65535));
    PROP_ASSERT(wcscmp(buf, L"P65535") == 0);

    PROP_ASSERT(FormatPrefixUIntW(buf, sizeof(buf) / sizeof(buf[0]), L"Max=", ULONG_MAX));
    wchar_t expectedMax[64];
    swprintf_s(expectedMax, L"Max=%lu", ULONG_MAX);
    PROP_ASSERT(wcscmp(buf, expectedMax) == 0);

    // Exact fit: "ab" (2) + "42" (2) + '\0' (1) = 5
    wchar_t exact[5];
    PROP_ASSERT(FormatPrefixUIntW(exact, 5, L"ab", 42));
    PROP_ASSERT(wcscmp(exact, L"ab42") == 0);

    // One char short -> must fail and NUL-terminate
    wchar_t tooSmall[4];
    PROP_ASSERT(!FormatPrefixUIntW(tooSmall, 4, L"ab", 42));
    PROP_ASSERT(tooSmall[0] == L'\0');

    // Prefix alone overflows capacity
    PROP_ASSERT(!FormatPrefixUIntW(tooSmall, 3, L"abcd", 1));
    PROP_ASSERT(tooSmall[0] == L'\0');

    // Empty prefix boundary & cap=1
    wchar_t tiny[2];
    PROP_ASSERT(FormatPrefixUIntW(tiny, 2, L"", 0));
    PROP_ASSERT(wcscmp(tiny, L"0") == 0);
    PROP_ASSERT(!FormatPrefixUIntW(tiny, 1, L"", 0));
    PROP_ASSERT(tiny[0] == L'\0');
    PROP_ASSERT(!FormatPrefixUIntW(tiny, 1, L"A", 0));
    PROP_ASSERT(tiny[0] == L'\0');

    // Invalid args
    PROP_ASSERT(!FormatPrefixUIntW(nullptr, 10, L"a", 1));
    PROP_ASSERT(!FormatPrefixUIntW(buf, 0, L"a", 1));
    PROP_ASSERT(!FormatPrefixUIntW(buf, 10, nullptr, 1));
    PROP_ASSERT(buf[0] == L'\0');

    g_trackAllocs.store(false, std::memory_order_release);
    PROP_ASSERT(g_allocCount.load(std::memory_order_relaxed) == 0);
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

    // Graceful degradation on future Windows 11 builds missing Fill or Opacity
    {
        FakeTreeService onlyOpacity;
        onlyOpacity.omitFill = true;
        std::atomic<unsigned int> op1(UINT_MAX);
        std::atomic<unsigned int> fl1(UINT_MAX);
        PROP_ASSERT(ApplyClearToRectangle(&onlyOpacity, 50, op1, fl1));
        PROP_ASSERT(onlyOpacity.setOpacityCalls == 1);
        PROP_ASSERT(onlyOpacity.setFillCalls == 0);

        FakeTreeService onlyFill;
        onlyFill.omitOpacity = true;
        std::atomic<unsigned int> op2(UINT_MAX);
        std::atomic<unsigned int> fl2(UINT_MAX);
        PROP_ASSERT(ApplyClearToRectangle(&onlyFill, 51, op2, fl2));
        PROP_ASSERT(onlyFill.setFillCalls == 1);
        PROP_ASSERT(onlyFill.setOpacityCalls == 0);

        FakeTreeService neither;
        neither.omitFill = true;
        neither.omitOpacity = true;
        std::atomic<unsigned int> op3(UINT_MAX);
        std::atomic<unsigned int> fl3(UINT_MAX);
        PROP_ASSERT(!ApplyClearToRectangle(&neither, 52, op3, fl3));
    }

    // CreateInstance failure and transient SetProperty failure recovery
    {
        FakeTreeService createFailSvc;
        createFailSvc.failCreate = true;
        std::atomic<unsigned int> op(createFailSvc.activeOpacityIdx);
        std::atomic<unsigned int> fl(createFailSvc.activeFillIdx);
        PROP_ASSERT(!ApplyClearToRectangle(&createFailSvc, 60, op, fl));
        PROP_ASSERT(createFailSvc.getChainCalls == 1);
        PROP_ASSERT(createFailSvc.setOpacityCalls == 0);
        PROP_ASSERT(createFailSvc.setFillCalls == 0);
        PROP_ASSERT(op.load() == createFailSvc.activeOpacityIdx);
        PROP_ASSERT(fl.load() == createFailSvc.activeFillIdx);

        FakeTreeService setOnceFailSvc;
        setOnceFailSvc.failSetOnce = true;
        std::atomic<unsigned int> op2(setOnceFailSvc.activeOpacityIdx);
        std::atomic<unsigned int> fl2(setOnceFailSvc.activeFillIdx);
        PROP_ASSERT(ApplyClearToRectangle(&setOnceFailSvc, 61, op2, fl2));
        PROP_ASSERT(setOnceFailSvc.getChainCalls == 1);
        PROP_ASSERT(setOnceFailSvc.setOpacityCalls == 1);
        PROP_ASSERT(setOnceFailSvc.setFillCalls == 2);
    }

    // Null & failure safety
    FakeTreeService failSvc;
    failSvc.failGetChain = true;
    std::atomic<unsigned int> opIdx(UINT_MAX);
    std::atomic<unsigned int> flIdx(UINT_MAX);
    PROP_ASSERT(!ApplyClearToRectangle<FakeTreeService>(nullptr, 1, opIdx, flIdx));
    PROP_ASSERT(!ApplyClearToRectangle(&failSvc, 0, opIdx, flIdx));
    PROP_ASSERT(!ApplyClearToRectangle(&failSvc, 1, opIdx, flIdx));

    // FreePropertyChain null & partial-null cleanup (validated under ASan)
    FreePropertyChain(nullptr, 0, nullptr, 0);
    {
        auto* srcs = static_cast<PropertyChainSource*>(CoTaskMemAlloc(sizeof(PropertyChainSource) * 2));
        auto* vals = static_cast<PropertyChainValue*>(CoTaskMemAlloc(sizeof(PropertyChainValue) * 2));
        PROP_ASSERT(srcs != nullptr && vals != nullptr);
        std::memset(srcs, 0, sizeof(PropertyChainSource) * 2);
        std::memset(vals, 0, sizeof(PropertyChainValue) * 2);
        srcs[0].Name = SysAllocString(L"Style");
        srcs[1].TargetType = SysAllocString(L"Rectangle");
        vals[0].PropertyName = SysAllocString(L"Fill");
        vals[0].DeclaringType = SysAllocString(L"Shape");
        vals[1].Value = SysAllocString(L"0");
        vals[1].ItemType = SysAllocString(L"Double");
        FreePropertyChain(srcs, 2, vals, 2);
    }
}

static void TestComNullAndLifetimeInvariants()
{
    PROP_ASSERT(g_refCount.load() == 0);
    PROP_ASSERT(DllCanUnloadNow() == S_OK);
    PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, nullptr) == E_POINTER);
    IUnknown* outObj = nullptr;
    PROP_ASSERT(DllGetClassObject(IID_IUnknown, IID_IClassFactory, reinterpret_cast<void**>(&outObj)) == CLASS_E_CLASSNOTAVAILABLE);
    PROP_ASSERT(outObj == nullptr);
    PROP_ASSERT(g_refCount.load() == 0);

    IClassFactory* factory = nullptr;
    PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, reinterpret_cast<void**>(&factory)) == S_OK);
    PROP_ASSERT(factory != nullptr);
    PROP_ASSERT(DllCanUnloadNow() == S_FALSE);
    PROP_ASSERT(factory->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(factory->QueryInterface(IID_IObjectWithSite, reinterpret_cast<void**>(&outObj)) == E_NOINTERFACE);
    PROP_ASSERT(outObj == nullptr);
    PROP_ASSERT(factory->CreateInstance(nullptr, IID_IUnknown, nullptr) == E_POINTER);

    IUnknown* dummyOuter = reinterpret_cast<IUnknown*>(factory);
    PROP_ASSERT(factory->CreateInstance(dummyOuter, IID_IUnknown, reinterpret_cast<void**>(&outObj)) == CLASS_E_NOAGGREGATION);

    IObjectWithSite* site = nullptr;
    PROP_ASSERT(factory->CreateInstance(nullptr, IID_IObjectWithSite, reinterpret_cast<void**>(&site)) == S_OK);
    PROP_ASSERT(site != nullptr);
    PROP_ASSERT(site->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(site->QueryInterface(IID_IClassFactory, reinterpret_cast<void**>(&outObj)) == E_NOINTERFACE);
    PROP_ASSERT(outObj == nullptr);
    PROP_ASSERT(site->GetSite(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(site->GetSite(IID_IUnknown, reinterpret_cast<void**>(&outObj)) == E_FAIL);
    PROP_ASSERT(site->SetSite(nullptr) == S_OK);

    VisualTreeWatcher* watcher = new VisualTreeWatcher(nullptr);
    PROP_ASSERT(watcher->QueryInterface(IID_IUnknown, nullptr) == E_POINTER);
    PROP_ASSERT(watcher->QueryInterface(IID_IClassFactory, reinterpret_cast<void**>(&outObj)) == E_NOINTERFACE);
    PROP_ASSERT(outObj == nullptr);
    IVisualTreeServiceCallback* cb1 = nullptr;
    IVisualTreeServiceCallback2* cb2 = nullptr;
    PROP_ASSERT(watcher->QueryInterface(__uuidof(IVisualTreeServiceCallback), reinterpret_cast<void**>(&cb1)) == S_OK);
    PROP_ASSERT(cb1 != nullptr);
    PROP_ASSERT(watcher->QueryInterface(__uuidof(IVisualTreeServiceCallback2), reinterpret_cast<void**>(&cb2)) == S_OK);
    PROP_ASSERT(cb2 != nullptr);
    PROP_ASSERT(watcher->OnElementStateChanged(1, static_cast<VisualElementState>(0), nullptr) == S_OK);
    cb2->Release();
    cb1->Release();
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

    // Architecture compatibility guard (x64 vs ARM64/WOW64)
    PROP_ASSERT(IsCompatibleTargetArchitecture(kMachineUnknown, kMachineAmd64, kMachineUnknown, kMachineAmd64));
    PROP_ASSERT(!IsCompatibleTargetArchitecture(kMachineAmd64, kMachineArm64, kMachineUnknown, kMachineArm64));
    PROP_ASSERT(!IsCompatibleTargetArchitecture(kMachineI386, kMachineAmd64, kMachineUnknown, kMachineAmd64));
    PROP_ASSERT(!IsCompatibleTargetArchitecture(kMachineUnknown, kMachineArm64, kMachineUnknown, kMachineArm64));

    // Trusted Explorer image path validation (anti-PID-reuse / Shell_TrayWnd spoofing)
    PROP_ASSERT(IsTrustedExplorerImagePath(L"C:\\Windows\\explorer.exe", L"C:\\Windows"));
    PROP_ASSERT(IsTrustedExplorerImagePath(L"\\\\?\\C:\\WINDOWS\\EXPLORER.EXE", L"\\\\?\\C:\\Windows\\"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Windows\\System32\\explorer.exe", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Windows-evil\\explorer.exe", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Temp\\explorer.exe", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Windows\\notepad.exe", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Windows\\explorer.exe", L""));

    // CLI retry argument clamping & oversized log truncation guard
    PROP_ASSERT(ClampRetryAttempts(-5) == 1);
    PROP_ASSERT(ClampRetryAttempts(0) == 1);
    PROP_ASSERT(ClampRetryAttempts(3) == 3);
    PROP_ASSERT(ClampRetryAttempts(99999) == 20);
    PROP_ASSERT(ClampRetryDelaySec(-10) == 0);
    PROP_ASSERT(ClampRetryDelaySec(12) == 12);
    PROP_ASSERT(ClampRetryDelaySec(999999) == 300);
    PROP_ASSERT(!ShouldTruncateOversizedLog(65536ULL));
    PROP_ASSERT(!ShouldTruncateOversizedLog(4194303ULL));
    PROP_ASSERT(ShouldTruncateOversizedLog(4194304ULL));
    PROP_ASSERT(ShouldTruncateOversizedLog(10000000ULL));

    // Process creation time identity guard (anti-PID-reuse between inspection and retry)
    PROP_ASSERT(IsSameProcessCreationTime(123u, 456u, 123u, 456u));
    PROP_ASSERT(!IsSameProcessCreationTime(123u, 456u, 124u, 456u));
    PROP_ASSERT(!IsSameProcessCreationTime(123u, 456u, 123u, 457u));
    PROP_ASSERT(!IsSameProcessCreationTime(0u, 0u, 0u, 0u));
    PROP_ASSERT(!IsSameProcessCreationTime(0u, 0u, 1u, 0u));
    PROP_ASSERT(!IsSameProcessCreationTime(1u, 0u, 0u, 0u));
    PROP_ASSERT(IsSameProcessCreationTime(0u, 1u, 0u, 1u));
    PROP_ASSERT(IsSameProcessCreationTime(1u, 0u, 1u, 0u));
    PROP_ASSERT(IsSameProcessCreationTime(UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX));

    // Additional InjectCore string/path/clamp/rotation/retry edge cases
    PROP_ASSERT(AsciiToLowerW(L'A') == L'a');
    PROP_ASSERT(AsciiToLowerW(L'Z') == L'z');
    PROP_ASSERT(AsciiToLowerW(L'@') == L'@');
    PROP_ASSERT(AsciiToLowerW(L'[') == L'[');
    PROP_ASSERT(AsciiToLowerW(L'9') == L'9');
    PROP_ASSERT(AsciiToLowerW(L'\u00C9') == L'\u00C9');
    PROP_ASSERT(EqualsIgnoreCaseW(L"", L""));
    PROP_ASSERT(!EqualsIgnoreCaseW(L"a", L"ab"));
    PROP_ASSERT(!EqualsIgnoreCaseW(L"\u00E9", L"\u00C9"));

    PROP_ASSERT(StripExtendedPrefix(L"\\\\?\\C:\\dir\\a.dll") == L"C:\\dir\\a.dll");
    PROP_ASSERT(StripExtendedPrefix(L"\\\\?\\UNC\\srv\\share\\a.dll") == L"\\\\srv\\share\\a.dll");
    PROP_ASSERT(StripExtendedPrefix(L"\\\\?\\unc\\srv\\share\\a.dll") == L"\\\\srv\\share\\a.dll");
    PROP_ASSERT(StripExtendedPrefix(L"\\\\?") == L"\\\\?");
    PROP_ASSERT(StripExtendedPrefix(L"\\\\srv\\share") == L"\\\\srv\\share");

    PROP_ASSERT(TrimTrailingSlashesW(L"C:\\") == L"C:\\");
    PROP_ASSERT(TrimTrailingSlashesW(L"C:\\\\") == L"C:\\");
    PROP_ASSERT(TrimTrailingSlashesW(L"C:\\dir\\/") == L"C:\\dir");
    PROP_ASSERT(TrimTrailingSlashesW(L"/") == L"/");
    PROP_ASSERT(TrimTrailingSlashesW(L"").empty());

    PROP_ASSERT(ExtractLeafNameW(nullptr) == nullptr);
    PROP_ASSERT(std::wcscmp(ExtractLeafNameW(L""), L"") == 0);
    PROP_ASSERT(std::wcscmp(ExtractLeafNameW(L"TaskbarClear.dll"), L"TaskbarClear.dll") == 0);
    PROP_ASSERT(std::wcscmp(ExtractLeafNameW(L"C:/a/b/TaskbarClear.dll"), L"TaskbarClear.dll") == 0);
    PROP_ASSERT(std::wcscmp(ExtractLeafNameW(L"C:\\a\\b\\"), L"") == 0);

    PROP_ASSERT(!IsTaskbarClearModulePath(L""));
    PROP_ASSERT(IsTaskbarClearModulePath(L"TaskbarClear.dll"));
    PROP_ASSERT(IsTaskbarClearModulePath(L"C:/a/b/TASKBARCLEAR.DLL"));
    PROP_ASSERT(!IsTaskbarClearModulePath(L"C:\\a\\TaskbarClear.dll\\"));
    PROP_ASSERT(!IsTaskbarClearModulePath(L"C:\\a\\FakeTaskbarClear.dll"));
    PROP_ASSERT(!IsTaskbarClearModulePath(L"C:\\a\\TaskbarClear.dll.bak"));

    PROP_ASSERT(ValidateTrustedDllPath(L"\\\\?\\UNC\\srv\\share\\bin", L"\\\\?\\unc\\srv\\share\\bin\\TaskbarClear.dll", true));
    PROP_ASSERT(ValidateTrustedDllPath(L"C:\\", L"C:\\TaskbarClear.dll", true));
    PROP_ASSERT(ValidateTrustedDllPath(L"C:/repo/bin", L"C:/repo/bin/TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\bin\\sub\\TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"C:\\repo\\bin\\", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"", L"C:\\repo\\bin\\TaskbarClear.dll", true));
    PROP_ASSERT(!ValidateTrustedDllPath(L"C:\\repo\\bin", L"", true));

    PROP_ASSERT(IsTrustedExplorerImagePath(L"C:\\explorer.exe", L"C:\\"));
    PROP_ASSERT(IsTrustedExplorerImagePath(L"C:\\Windows\\explorer.exe", L"\\\\?\\C:\\Windows\\"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"C:\\Windows\\explorer.exe.bak", L"C:\\Windows"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"explorer.exe", L"\\\\?\\"));
    PROP_ASSERT(!IsTrustedExplorerImagePath(L"\\\\?\\UNC\\host\\share\\explorer.exe", L"C:\\Windows"));

    PROP_ASSERT(ClampRetryAttempts(INT_MIN) == 1);
    PROP_ASSERT(ClampRetryAttempts(20) == 20);
    PROP_ASSERT(ClampRetryAttempts(21) == 20);
    PROP_ASSERT(ClampRetryAttempts(INT_MAX) == 20);
    PROP_ASSERT(ClampRetryDelaySec(INT_MIN) == 0);
    PROP_ASSERT(ClampRetryDelaySec(-1) == 0);
    PROP_ASSERT(ClampRetryDelaySec(0) == 0);
    PROP_ASSERT(ClampRetryDelaySec(300) == 300);
    PROP_ASSERT(ClampRetryDelaySec(301) == 300);
    PROP_ASSERT(ClampRetryDelaySec(INT_MAX) == 300);

    PROP_ASSERT(!ShouldTruncateOversizedLog(0ULL, 1ULL));
    PROP_ASSERT(ShouldTruncateOversizedLog(0ULL, 0ULL));
    PROP_ASSERT(ShouldTruncateOversizedLog(1ULL, 1ULL));
    PROP_ASSERT(ShouldTruncateOversizedLog(UINT64_MAX));

    PROP_ASSERT(ComputeBackoffDelayMs(-100) == 50u);
    PROP_ASSERT(ComputeBackoffDelayMs(-1) == 50u);
    PROP_ASSERT(ComputeBackoffDelayMs(0) == 50u);
    PROP_ASSERT(ComputeBackoffDelayMs(1) == 100u);
    PROP_ASSERT(ComputeBackoffDelayMs(2) == 200u);
    PROP_ASSERT(ComputeBackoffDelayMs(3) == 400u);
    PROP_ASSERT(ComputeBackoffDelayMs(4) == 500u);
    PROP_ASSERT(ComputeBackoffDelayMs(INT_MAX) == 500u);

    PROP_ASSERT(RotateLogContent("short\n", 64, 5) == "short\n");
    PROP_ASSERT(RotateLogContent("exact", 5, 1) == "exact");
    PROP_ASSERT(RotateLogContent("0123456789", 4, 0).empty());
    PROP_ASSERT(RotateLogContent("0123456789", 0, 5).empty());
    PROP_ASSERT(RotateLogContent("abcdefghij", 4, 5) == "ghij");
    {
        std::string noTrailing = "old-1\nold-2\nkeep-1\nkeep-2";
        std::string res = RotateLogContent(noTrailing, 13, 2);
        PROP_ASSERT(res.size() <= 13);
        PROP_ASSERT(res == "keep-1\nkeep-2");
    }

    {
        int calls = 0;
        int sleeps = 0;
        int rc = RunRetryLoop(
            0,
            -5,
            [&](int attempt) -> int {
                PROP_ASSERT(attempt == 1);
                ++calls;
                return 7;
            },
            [&](int) { ++sleeps; });
        PROP_ASSERT(calls == 1 && sleeps == 0 && rc == 7);

        int seenDelay = -1;
        calls = 0;
        sleeps = 0;
        rc = RunRetryLoop(
            2,
            -5,
            [&](int attempt) -> int {
                ++calls;
                return (attempt == 1) ? 3 : 0;
            },
            [&](int d) {
                seenDelay = d;
                ++sleeps;
            });
        PROP_ASSERT(calls == 2 && sleeps == 1 && seenDelay == 0 && rc == 0);
    }

    PROP_ASSERT(ResolveEffectiveMachine(kMachineUnknown, kMachineAmd64) == kMachineAmd64);
    PROP_ASSERT(ResolveEffectiveMachine(kMachineI386, kMachineAmd64) == kMachineI386);
    PROP_ASSERT(IsCompatibleTargetArchitecture(kMachineUnknown, kMachineArm64, kMachineUnknown, kMachineArm64, kMachineArm64));
    PROP_ASSERT(!IsCompatibleTargetArchitecture(kMachineUnknown, kMachineUnknown, kMachineUnknown, kMachineUnknown));
}

struct MockVisualTreeService3 final : public IVisualTreeService3 {
    std::atomic<long> m_refCount{1};
    std::atomic<int> adviseCount{0};
    std::atomic<int> unadviseCount{0};
    std::atomic<int> getChainCount{0};
    HRESULT adviseHr = S_OK;
    bool succeedApply = false;
    HANDLE onAdviseEntered = nullptr;
    HANDLE allowAdviseReturn = nullptr;
    HANDLE onUnadviseDone = nullptr;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown ||
            riid == __uuidof(IVisualTreeService) ||
            riid == __uuidof(IVisualTreeService2) ||
            riid == __uuidof(IVisualTreeService3)) {
            *ppv = static_cast<IVisualTreeService3*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        return static_cast<ULONG>(m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1);
    }

    HRESULT STDMETHODCALLTYPE AdviseVisualTreeChange(IVisualTreeServiceCallback*) override
    {
        adviseCount.fetch_add(1, std::memory_order_acq_rel);
        if (onAdviseEntered) {
            SetEvent(onAdviseEntered);
        }
        if (allowAdviseReturn) {
            WaitForSingleObject(allowAdviseReturn, 5000);
        }
        return adviseHr;
    }

    HRESULT STDMETHODCALLTYPE UnadviseVisualTreeChange(IVisualTreeServiceCallback*) override
    {
        unadviseCount.fetch_add(1, std::memory_order_acq_rel);
        if (onUnadviseDone) {
            SetEvent(onUnadviseDone);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEnums(unsigned int*, EnumType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateInstance(BSTR, BSTR, InstanceHandle* pInstanceHandle) override
    {
        if (!succeedApply) {
            return E_NOTIMPL;
        }
        if (pInstanceHandle) {
            *pInstanceHandle = 42;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValuesChain(
        InstanceHandle, unsigned int* pSourceCount, PropertyChainSource** ppPropertySources, unsigned int* pPropertyCount, PropertyChainValue** ppPropertyValues) override
    {
        getChainCount.fetch_add(1, std::memory_order_acq_rel);
        if (!succeedApply) {
            return E_FAIL;
        }
        auto* vals = static_cast<PropertyChainValue*>(CoTaskMemAlloc(sizeof(PropertyChainValue) * 2));
        if (!vals) {
            return E_OUTOFMEMORY;
        }
        std::memset(vals, 0, sizeof(PropertyChainValue) * 2);
        vals[0].PropertyName = SysAllocString(L"Fill");
        vals[0].Index = 1;
        vals[1].PropertyName = SysAllocString(L"Opacity");
        vals[1].Index = 2;
        *pSourceCount = 0;
        *ppPropertySources = nullptr;
        *pPropertyCount = 2;
        *ppPropertyValues = vals;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetProperty(InstanceHandle, InstanceHandle, unsigned int) override
    {
        return succeedApply ? S_OK : E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE ClearProperty(InstanceHandle, unsigned int) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCollectionCount(InstanceHandle, unsigned int*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCollectionElements(
        InstanceHandle, unsigned int, unsigned int*, CollectionElementValue**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddChild(InstanceHandle, InstanceHandle, unsigned int) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RemoveChild(InstanceHandle, unsigned int) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ClearChildren(InstanceHandle) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPropertyIndex(InstanceHandle, LPCWSTR, unsigned int*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetProperty(InstanceHandle, unsigned int, InstanceHandle*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ReplaceResource(InstanceHandle, InstanceHandle, InstanceHandle) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RenderTargetBitmap(
        InstanceHandle, RenderTargetBitmapOptions, unsigned int, unsigned int, IBitmapData**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ResolveResource(
        InstanceHandle, LPCWSTR, ResourceType, unsigned int) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDictionaryItem(
        InstanceHandle, LPCWSTR, BOOL, InstanceHandle*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddDictionaryItem(
        InstanceHandle, InstanceHandle, InstanceHandle) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RemoveDictionaryItem(InstanceHandle, InstanceHandle) override { return E_NOTIMPL; }
};

static bool WaitForGlobalRefCount(long expected, DWORD timeoutMs = 5000)
{
    ULONGLONG start = GetTickCount64();
    while (g_refCount.load(std::memory_order_acquire) != expected) {
        if (GetTickCount64() - start >= timeoutMs) {
            return false;
        }
        Sleep(1);
    }
    return true;
}

static void TestSiteLifecycleAndConcurrency()
{
    PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);

    // 1. Nominal SetSite(&mock) -> SetSite(nullptr) -> Release
    {
        MockVisualTreeService3 mock;
        mock.onAdviseEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        mock.onUnadviseDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        PROP_ASSERT(mock.onAdviseEntered != nullptr && mock.onUnadviseDone != nullptr);

        auto* site = new TaskbarTAPSite();
        PROP_ASSERT(site->SetSite(static_cast<IVisualTreeService3*>(&mock)) == S_OK);
        PROP_ASSERT(WaitForSingleObject(mock.onAdviseEntered, 5000) == WAIT_OBJECT_0);
        // site (+1) + watcher (+1) once AdviseVisualTreeThreadProc exits
        PROP_ASSERT(WaitForGlobalRefCount(2, 5000));
        PROP_ASSERT(mock.adviseCount.load(std::memory_order_acquire) == 1);

        PROP_ASSERT(site->SetSite(nullptr) == S_OK);
        PROP_ASSERT(WaitForSingleObject(mock.onUnadviseDone, 5000) == WAIT_OBJECT_0);
        PROP_ASSERT(mock.unadviseCount.load(std::memory_order_acquire) == 1);

        site->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(DllCanUnloadNow() == S_OK);
        PROP_ASSERT(mock.m_refCount.load(std::memory_order_acquire) == 1);

        CloseHandle(mock.onAdviseEntered);
        CloseHandle(mock.onUnadviseDone);
    }

    // 2. Race: SetSite(nullptr) / Detach while AdviseVisualTreeChange is blocked
    {
        MockVisualTreeService3 mock;
        mock.onAdviseEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        mock.allowAdviseReturn = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        mock.onUnadviseDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        PROP_ASSERT(mock.onAdviseEntered && mock.allowAdviseReturn && mock.onUnadviseDone);

        auto* site = new TaskbarTAPSite();
        PROP_ASSERT(site->SetSite(static_cast<IVisualTreeService3*>(&mock)) == S_OK);
        PROP_ASSERT(WaitForSingleObject(mock.onAdviseEntered, 5000) == WAIT_OBJECT_0);

        // Detach while AdviseVisualTreeChange has not returned yet
        PROP_ASSERT(site->SetSite(nullptr) == S_OK);
        PROP_ASSERT(mock.unadviseCount.load(std::memory_order_acquire) == 0);

        // Allow AdviseVisualTreeChange to return -> AdviseIfActive must immediately Unadvise
        SetEvent(mock.allowAdviseReturn);
        PROP_ASSERT(WaitForSingleObject(mock.onUnadviseDone, 5000) == WAIT_OBJECT_0);
        // Only `site` remains alive until Release()
        PROP_ASSERT(WaitForGlobalRefCount(1, 5000));
        PROP_ASSERT(mock.adviseCount.load(std::memory_order_acquire) == 1);
        PROP_ASSERT(mock.unadviseCount.load(std::memory_order_acquire) == 1);

        site->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(mock.m_refCount.load(std::memory_order_acquire) == 1);

        CloseHandle(mock.onAdviseEntered);
        CloseHandle(mock.allowAdviseReturn);
        CloseHandle(mock.onUnadviseDone);
    }

    // 3. Windows.UI.Xaml.dll lifecycle: immediate site->Release() after SetSite() must NOT detach watcher
    {
        TaskbarClearStatus releaseStatus{};
        releaseStatus.version = kTaskbarClearStatusVersion;
        g_statusView.store(&releaseStatus, std::memory_order_release);

        MockVisualTreeService3 mock;
        mock.onAdviseEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        mock.allowAdviseReturn = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        PROP_ASSERT(mock.onAdviseEntered && mock.allowAdviseReturn);

        auto* site = new TaskbarTAPSite();
        PROP_ASSERT(site->SetSite(static_cast<IVisualTreeService3*>(&mock)) == S_OK);
        PROP_ASSERT(WaitForSingleObject(mock.onAdviseEntered, 5000) == WAIT_OBJECT_0);

        // Release site immediately while AdviseVisualTreeChange is still running
        site->Release();
        SetEvent(mock.allowAdviseReturn);

        PROP_ASSERT(WaitForGlobalRefCount(0, 5000));
        PROP_ASSERT(mock.adviseCount.load(std::memory_order_acquire) == 1);
        PROP_ASSERT(mock.unadviseCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(releaseStatus.stage == StageAdvise);
        PROP_ASSERT(mock.m_refCount.load(std::memory_order_acquire) == 1);

        g_statusView.store(nullptr, std::memory_order_release);
        CloseHandle(mock.onAdviseEntered);
        CloseHandle(mock.allowAdviseReturn);
    }

    // 4. Detach before AdviseIfActive + OnVisualTreeChange after Detach
    {
        MockVisualTreeService3 mock;
        auto* watcher = new VisualTreeWatcher(static_cast<IVisualTreeService3*>(&mock));
        watcher->Detach();
        watcher->AdviseIfActive(static_cast<IVisualTreeService3*>(&mock));
        PROP_ASSERT(mock.adviseCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(mock.unadviseCount.load(std::memory_order_acquire) == 0);

        VisualElement el{};
        el.Name = const_cast<BSTR>(L"BackgroundFill");
        el.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Shapes.Rectangle");
        el.Handle = 123;
        PROP_ASSERT(watcher->OnVisualTreeChange(ParentChildRelation{}, el, Add) == S_OK);
        PROP_ASSERT(mock.getChainCount.load(std::memory_order_acquire) == 0);

        watcher->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(mock.m_refCount.load(std::memory_order_acquire) == 1);
    }

    // 5. LockServer underflow guard
    {
        IClassFactory* factory = nullptr;
        PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, reinterpret_cast<void**>(&factory)) == S_OK);
        long baseline = g_refCount.load(std::memory_order_acquire);
        PROP_ASSERT(baseline == 1);

        PROP_ASSERT(factory->LockServer(FALSE) == S_OK);
        PROP_ASSERT(factory->LockServer(FALSE) == S_OK);
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == baseline);

        PROP_ASSERT(factory->LockServer(TRUE) == S_OK);
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == baseline + 1);
        PROP_ASSERT(factory->LockServer(FALSE) == S_OK);
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == baseline);
        PROP_ASSERT(factory->LockServer(FALSE) == S_OK);
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == baseline);

        factory->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);
        PROP_ASSERT(DllCanUnloadNow() == S_OK);
    }

    // 6. ShouldContinueIxdeRetries bounds
    PROP_ASSERT(ShouldContinueIxdeRetries(0, 0, 0));
    PROP_ASSERT(ShouldContinueIxdeRetries(59, 1, 89999ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(60, 0, 1000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(2, 2, 1000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(1, 0, 90000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(0, 0, 0, 0, 2, 90000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(0, 0, 0, 60, 0, 90000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(0, 0, 0, 60, 2, 0ULL));
    PROP_ASSERT(ShouldContinueIxdeRetries(2, 2, 1000ULL, 60, 3, 90000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(2, 3, 1000ULL, 60, 3, 90000ULL));
    PROP_ASSERT(!ShouldContinueIxdeRetries(0, 0, UINT64_MAX));

    // 7. TaskbarClearStatus telemetry transitions & stage helpers
    {
        static_assert(kTaskbarClearStatusVersion == 2u, "Unexpected status version");
        PROP_ASSERT(StageFailed < StageInit);
        PROP_ASSERT(StageInit < StageLoadWux);
        PROP_ASSERT(StageLoadWux < StageIxde);
        PROP_ASSERT(StageIxde < StageSetSite);
        PROP_ASSERT(StageSetSite < StageAdvise);
        PROP_ASSERT(StageAdvise < StageApplied);

        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageFailed), "failed") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageInit), "init") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageLoadWux), "load-wux") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageIxde), "ixde") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageSetSite), "set-site") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageAdvise), "advise-ok") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(StageApplied), "applied") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(99), "unknown") == 0);
        PROP_ASSERT(std::strcmp(TaskbarClearStageName(INT_MIN), "unknown") == 0);

        PROP_ASSERT(!IsTapActiveStage(INT_MIN));
        PROP_ASSERT(!IsTapActiveStage(StageFailed));
        PROP_ASSERT(!IsTapActiveStage(StageInit));
        PROP_ASSERT(!IsTapActiveStage(StageLoadWux));
        PROP_ASSERT(!IsTapActiveStage(StageIxde));
        PROP_ASSERT(!IsTapActiveStage(StageSetSite));
        PROP_ASSERT(IsTapActiveStage(StageAdvise));
        PROP_ASSERT(IsTapActiveStage(StageApplied));

        TaskbarClearStatus status{};
        status.version = kTaskbarClearStatusVersion;
        g_statusView.store(&status, std::memory_order_release);

        MockVisualTreeService3 mock;
        mock.succeedApply = true;
        mock.onAdviseEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        mock.onUnadviseDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        PROP_ASSERT(mock.onAdviseEntered && mock.onUnadviseDone);

        IClassFactory* factory = nullptr;
        PROP_ASSERT(DllGetClassObject(CLSID_TaskbarTAPSite, IID_IClassFactory, reinterpret_cast<void**>(&factory)) == S_OK);
        PROP_ASSERT(factory != nullptr);
        PROP_ASSERT(status.factoryCalls == 1);

        IObjectWithSite* siteObj = nullptr;
        PROP_ASSERT(factory->CreateInstance(nullptr, IID_IObjectWithSite, reinterpret_cast<void**>(&siteObj)) == S_OK);
        PROP_ASSERT(siteObj != nullptr);
        PROP_ASSERT(siteObj->SetSite(static_cast<IVisualTreeService3*>(&mock)) == S_OK);
        PROP_ASSERT(status.siteCalls == 1);

        // GetSite returns active site with proper AddRef/Release symmetry
        IUnknown* gotSite = nullptr;
        PROP_ASSERT(siteObj->GetSite(IID_IUnknown, reinterpret_cast<void**>(&gotSite)) == S_OK);
        PROP_ASSERT(gotSite != nullptr);
        gotSite->Release();

        PROP_ASSERT(WaitForSingleObject(mock.onAdviseEntered, 5000) == WAIT_OBJECT_0);
        // factory (+1) + siteObj (+1) + watcher (+1) once AdviseVisualTreeThreadProc exits
        PROP_ASSERT(WaitForGlobalRefCount(3, 5000));
        PROP_ASSERT(status.lastHr == S_OK);
        PROP_ASSERT(status.stage == StageAdvise);

        auto* watcher = new VisualTreeWatcher(static_cast<IVisualTreeService3*>(&mock));
        VisualElement nonTarget{};
        nonTarget.Name = const_cast<BSTR>(L"RootGrid");
        nonTarget.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Controls.Grid");
        nonTarget.Handle = 10;
        PROP_ASSERT(watcher->OnVisualTreeChange(ParentChildRelation{}, nonTarget, Add) == S_OK);
        PROP_ASSERT(status.totalElements == 1);
        PROP_ASSERT(status.matchedRects == 0);
        PROP_ASSERT(status.appliedRects == 0);
        PROP_ASSERT(status.stage == StageAdvise);

        VisualElement target{};
        target.Name = const_cast<BSTR>(L"BackgroundFill");
        target.Type = const_cast<BSTR>(L"Windows.UI.Xaml.Shapes.Rectangle");
        target.Handle = 11;
        // Remove mutations must be ignored even for matching elements
        PROP_ASSERT(watcher->OnVisualTreeChange(ParentChildRelation{}, target, Remove) == S_OK);
        PROP_ASSERT(status.totalElements == 1);
        PROP_ASSERT(status.matchedRects == 0);
        PROP_ASSERT(status.appliedRects == 0);

        PROP_ASSERT(watcher->OnVisualTreeChange(ParentChildRelation{}, target, Add) == S_OK);
        PROP_ASSERT(status.totalElements == 2);
        PROP_ASSERT(status.matchedRects == 1);
        PROP_ASSERT(status.appliedRects == 1);
        PROP_ASSERT(status.stage == StageApplied);

        // Re-running AdviseIfActive must not downgrade StageApplied -> StageAdvise
        watcher->AdviseIfActive(static_cast<IVisualTreeService3*>(&mock));
        PROP_ASSERT(status.stage == StageApplied);

        watcher->Release();
        PROP_ASSERT(siteObj->SetSite(nullptr) == S_OK);
        PROP_ASSERT(siteObj->GetSite(IID_IUnknown, reinterpret_cast<void**>(&gotSite)) == E_FAIL);
        PROP_ASSERT(gotSite == nullptr);
        siteObj->Release();
        factory->Release();
        PROP_ASSERT(WaitForSingleObject(mock.onUnadviseDone, 5000) == WAIT_OBJECT_0);
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);
        CloseHandle(mock.onAdviseEntered);
        CloseHandle(mock.onUnadviseDone);

        // SetSite with an IUnknown that does not expose IVisualTreeService3 fails cleanly
        struct NonServiceSite final : public IUnknown {
            std::atomic<long> m_refCount{1};
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                if (riid == IID_IUnknown) {
                    *ppv = static_cast<IUnknown*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            ULONG STDMETHODCALLTYPE AddRef() override
            {
                return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
            }
            ULONG STDMETHODCALLTYPE Release() override
            {
                return static_cast<ULONG>(m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1);
            }
        };
        NonServiceSite badSite;
        auto* siteForBad = new TaskbarTAPSite();
        PROP_ASSERT(siteForBad->SetSite(&badSite) == E_NOINTERFACE);
        PROP_ASSERT(status.lastHr == E_NOINTERFACE);
        PROP_ASSERT(status.stage == StageFailed);
        PROP_ASSERT(badSite.m_refCount.load(std::memory_order_acquire) == 1);
        siteForBad->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);

        // Advise failure propagates HRESULT & StageFailed
        MockVisualTreeService3 failMock;
        failMock.adviseHr = E_FAIL;
        auto* failWatcher = new VisualTreeWatcher(static_cast<IVisualTreeService3*>(&failMock));
        failWatcher->AdviseIfActive(static_cast<IVisualTreeService3*>(&failMock));
        PROP_ASSERT(status.lastHr == E_FAIL);
        PROP_ASSERT(status.stage == StageFailed);
        failWatcher->Release();
        PROP_ASSERT(g_refCount.load(std::memory_order_acquire) == 0);

        g_statusView.store(nullptr, std::memory_order_release);
    }
}

int main()
{
    TestZeroAllocHotPath();
    TestFormatPrefixUIntW();
    TestApplyClearFuzz();
    TestComNullAndLifetimeInvariants();
    TestInjectCoreProperties();
    TestSiteLifecycleAndConcurrency();
    std::printf("ALL C++ PROPERTY TESTS PASSED\n");
    return 0;
}
