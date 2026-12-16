// TaskbarClearStatus.h — Zero-I/O shared-memory telemetry types for TaskbarClear.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>

constexpr uint32_t kTaskbarClearStatusVersion = 2u;

enum TaskbarClearStage : LONG {
    StageFailed = -1,
    StageInit = 0,
    StageLoadWux = 1,
    StageIxde = 2,
    StageSetSite = 3,
    StageAdvise = 4,
    StageApplied = 5
};

struct TaskbarClearStatus {
    uint32_t version;
    volatile LONG inProgress;
    volatile LONG stage;
    volatile LONG lastHr;
    volatile LONG attempts;
    volatile LONG totalElements;
    volatile LONG matchedRects;
    volatile LONG appliedRects;
    volatile LONG firstHr;
    volatile LONG ixdeOkCount;
    volatile LONG factoryCalls;
    volatile LONG siteCalls;
};

inline const char* TaskbarClearStageName(LONG stage)
{
    switch (stage) {
    case StageFailed: return "failed";
    case StageInit: return "init";
    case StageLoadWux: return "load-wux";
    case StageIxde: return "ixde";
    case StageSetSite: return "set-site";
    case StageAdvise: return "advise-ok";
    case StageApplied: return "applied";
    default: return "unknown";
    }
}

inline bool IsTapActiveStage(LONG stage)
{
    return stage >= StageAdvise;
}
