#pragma once

#include "CoreMinimal.h"
#include "Async/TaskGraphFwd.h"
#include "HAL/CriticalSection.h"
#include "RHIResources.h"

class FRHICommandListImmediate;

/** GPU timestamp query helper with an in-flight ring and non-blocking result reads. */
class FBoidsGPUTimer
{
public:
    FBoidsGPUTimer();
    ~FBoidsGPUTimer();

    FBoidsGPUTimer(const FBoidsGPUTimer&) = delete;
    FBoidsGPUTimer& operator=(const FBoidsGPUTimer&) = delete;

    void Initialize();
    void Release();

    /** Starts a timestamp query for the current frame. Returns slot index or INDEX_NONE. */
    int32 BeginQuery(FRHICommandListImmediate& RHICmdList);
    /** Ends the timestamp query for the slot returned by BeginQuery. */
    void EndQuery(FRHICommandListImmediate& RHICmdList, int32 SlotIndex);

    /** Non-blocking: returns true when a new GPU timing sample is available. */
    bool ConsumeLatestMs(double& OutTimeMs);

private:
    static constexpr int32 NumTimingSlots = 4;

    struct FSlot
    {
        FRHIPooledRenderQuery StartQuery;
        FRHIPooledRenderQuery EndQuery;
        FGraphEventRef Fence;
        bool bPending = false;
    };

    void Poll();
    void Reset();

    FRenderQueryPoolRHIRef TimingQueryPool;
    TArray<FSlot> TimingSlots;
    int32 NextTimingSlot = 0;

    FCriticalSection TimingMutex;
    double LatestGPUTimeMs = 0.0;
    bool bHasNewGPUTime = false;
};
