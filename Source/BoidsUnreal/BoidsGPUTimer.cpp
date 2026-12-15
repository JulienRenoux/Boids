#include "BoidsGPUTimer.h"

#include "DynamicRHI.h"
#include "HAL/PlatformTime.h"
#include "RHICommandList.h"
#include "RHIGlobals.h"

FBoidsGPUTimer::FBoidsGPUTimer() = default;

FBoidsGPUTimer::~FBoidsGPUTimer()
{
    Release();
}

void FBoidsGPUTimer::Initialize()
{
    Release();

    if (GSupportsTimestampRenderQueries)
    {
        TimingQueryPool = RHICreateRenderQueryPool(RQT_AbsoluteTime, NumTimingSlots * 2);
        TimingSlots.SetNum(NumTimingSlots);
        NextTimingSlot = 0;
    }
}

void FBoidsGPUTimer::Release()
{
    Reset();
}

void FBoidsGPUTimer::Reset()
{
    for (FSlot& Slot : TimingSlots)
    {
        if (!Slot.bPending)
        {
            continue;
        }

        if (Slot.Fence.IsValid() && !Slot.Fence->IsComplete())
        {
            FRHICommandListExecutor::WaitOnRHIThreadFence(Slot.Fence);
        }

        uint64 Ignored = 0;
        if (Slot.StartQuery.IsValid())
        {
            RHIGetRenderQueryResult(Slot.StartQuery.GetQuery(), Ignored, /*bWait=*/true);
        }
        if (Slot.EndQuery.IsValid())
        {
            RHIGetRenderQueryResult(Slot.EndQuery.GetQuery(), Ignored, /*bWait=*/true);
        }
        Slot.bPending = false;
        Slot.Fence = nullptr;
    }

    TimingSlots.Reset();
    TimingQueryPool = nullptr;
    NextTimingSlot = 0;

    {
        FScopeLock Lock(&TimingMutex);
        LatestGPUTimeMs = 0.0;
        bHasNewGPUTime = false;
    }
}

void FBoidsGPUTimer::Poll()
{
    for (FSlot& Slot : TimingSlots)
    {
        if (!Slot.bPending)
        {
            continue;
        }

        if (Slot.Fence.IsValid() && !Slot.Fence->IsComplete())
        {
            continue;
        }

        uint64 Begin = 0;
        uint64 End = 0;
        if (!RHIGetRenderQueryResult(Slot.StartQuery.GetQuery(), Begin, /*bWait=*/false)
            || !RHIGetRenderQueryResult(Slot.EndQuery.GetQuery(), End, /*bWait=*/false))
        {
            continue;
        }

        double TimeMs = 0.0;
        if (End >= Begin)
        {
            const double QueryDelta = static_cast<double>(End - Begin);
            const bool bIsVulkan = GDynamicRHI
                && FCString::Stricmp(GDynamicRHI->GetName(), TEXT("Vulkan")) == 0;
            if (bIsVulkan && End > 0)
            {
                const double CPUCyclesPerQueryUnit =
                    static_cast<double>(FPlatformTime::Cycles64()) / static_cast<double>(End);
                if (CPUCyclesPerQueryUnit > 100.0)
                {
                    TimeMs = QueryDelta * CPUCyclesPerQueryUnit
                        * FPlatformTime::GetSecondsPerCycle64() * 1000.0;
                }
                else
                {
                    TimeMs = QueryDelta / 1000.0;
                }
            }
            else
            {
                TimeMs = QueryDelta / 1000.0;
            }
        }

        {
            FScopeLock Lock(&TimingMutex);
            LatestGPUTimeMs = TimeMs;
            bHasNewGPUTime = true;
        }

        Slot.bPending = false;
        Slot.Fence = nullptr;
    }
}

int32 FBoidsGPUTimer::BeginQuery(FRHICommandListImmediate& RHICmdList)
{
    Poll();

    if (!TimingQueryPool.IsValid() || TimingSlots.Num() == 0)
    {
        return INDEX_NONE;
    }

    for (int32 Offset = 0; Offset < TimingSlots.Num(); ++Offset)
    {
        const int32 Index = (NextTimingSlot + Offset) % TimingSlots.Num();
        FSlot& Slot = TimingSlots[Index];
        if (Slot.bPending)
        {
            continue;
        }

        if (!Slot.StartQuery.IsValid())
        {
            Slot.StartQuery = TimingQueryPool->AllocateQuery();
            Slot.EndQuery = TimingQueryPool->AllocateQuery();
        }

        NextTimingSlot = (Index + 1) % TimingSlots.Num();
        RHICmdList.EndRenderQuery(Slot.StartQuery.GetQuery());
        return Index;
    }

    return INDEX_NONE;
}

void FBoidsGPUTimer::EndQuery(FRHICommandListImmediate& RHICmdList, int32 SlotIndex)
{
    if (!TimingSlots.IsValidIndex(SlotIndex))
    {
        return;
    }

    FSlot& Slot = TimingSlots[SlotIndex];
    RHICmdList.EndRenderQuery(Slot.EndQuery.GetQuery());
    Slot.Fence = RHICmdList.RHIThreadFence();
    Slot.bPending = true;
}

bool FBoidsGPUTimer::ConsumeLatestMs(double& OutTimeMs)
{
    FScopeLock Lock(&TimingMutex);
    if (!bHasNewGPUTime)
    {
        return false;
    }

    OutTimeMs = LatestGPUTimeMs;
    bHasNewGPUTime = false;
    return true;
}
