#include "BoidsGPUSim.h"

#include "BoidsSimShaders.h"
#include "DynamicRHI.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphResources.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "RHIGlobals.h"

struct FBoidsGPUSim::FState
{
    static constexpr int32 NumStateBuffers = 3;
    static constexpr int32 NumReadbackBuffers = 3;
    static constexpr int32 NumTimingSlots = 4;

    /** Persistent double/triple-buffered simulation state. */
    TRefCountPtr<FRDGPooledBuffer> StateBuffers[NumStateBuffers];
    uint32 NumBoids = 0;
    int32 ReadIndex = 0;
    int32 WriteIndex = 1;

    /** Incremented on reset so stale in-flight readbacks are ignored. */
    uint32 Generation = 0;

    struct FReadbackSlot
    {
        TUniquePtr<FRHIGPUBufferReadback> Readback;
        bool bPending = false;
        uint32 Generation = 0;
    };

    TArray<FReadbackSlot> Readbacks;

    FCriticalSection LatestMutex;
    TArray<FBoidGPUData> Latest;
    bool bHasNewData = false;

    struct FGPUTimingSlot
    {
        FRHIPooledRenderQuery StartQuery;
        FRHIPooledRenderQuery EndQuery;
        FGraphEventRef Fence;
        bool bPending = false;
    };

    FRenderQueryPoolRHIRef TimingQueryPool;
    TArray<FGPUTimingSlot> TimingSlots;
    int32 NextTimingSlot = 0;

    FCriticalSection TimingMutex;
    double LatestGPUTimeMs = 0.0;
    bool bHasNewGPUTime = false;

    void CreateResources(FRHICommandListImmediate& RHICmdList, const TArray<FBoidGPUData>& InitialStates, bool bIsReset);
    void RunFrame(FRHICommandListImmediate& RHICmdList, const FBoidsSimParams& Params);
    void PollReadbacks();
    void PollGPUTimings();
    void ResetGPUTimings();
    FGPUTimingSlot* GetFreeTimingSlot();
    bool ConsumeGPUTimeMs(double& OutTimeMs);
    void ReleaseResources();
};

void FBoidsGPUSim::FState::CreateResources(
    FRHICommandListImmediate& RHICmdList,
    const TArray<FBoidGPUData>& InitialStates,
    bool bIsReset)
{
    NumBoids = static_cast<uint32>(InitialStates.Num());
    ReadIndex = 0;
    WriteIndex = 1;

    if (bIsReset)
    {
        ++Generation;
    }
    else
    {
        Generation = 0;
    }

    ResetGPUTimings();

    // Drop pending readbacks and previous state. RHI resources are ref-counted,
    // so copies already in flight keep their staging buffers alive.
    Readbacks.Reset();
    Readbacks.SetNum(NumReadbackBuffers);

    for (TRefCountPtr<FRDGPooledBuffer>& Buffer : StateBuffers)
    {
        Buffer = nullptr;
    }

    {
        FScopeLock Lock(&LatestMutex);
        Latest.Reset();
        bHasNewData = false;
    }

    if (NumBoids == 0)
    {
        return;
    }

    if (GSupportsTimestampRenderQueries)
    {
        TimingQueryPool = RHICreateRenderQueryPool(RQT_AbsoluteTime, NumTimingSlots * 2);
        TimingSlots.SetNum(NumTimingSlots);
        NextTimingSlot = 0;
    }

    FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("BoidsSimInit"));
    for (int32 BufferIndex = 0; BufferIndex < NumStateBuffers; ++BufferIndex)
    {
        FRDGBufferRef InitialBuffer = CreateStructuredBuffer(
            GraphBuilder,
            *FString::Printf(TEXT("Boids.InitialState%d"), BufferIndex),
            InitialStates);
        GraphBuilder.QueueBufferExtraction(InitialBuffer, &StateBuffers[BufferIndex]);
    }
    GraphBuilder.Execute();
}

void FBoidsGPUSim::FState::PollGPUTimings()
{
    for (FGPUTimingSlot& Slot : TimingSlots)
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
                // This engine's Vulkan path stores calibrated CPU-timeline ticks in
                // the query result before RHIGetRenderQueryResult rescales it as if
                // it were a raw GPU timestamp.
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

void FBoidsGPUSim::FState::ResetGPUTimings()
{
    for (FGPUTimingSlot& Slot : TimingSlots)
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

FBoidsGPUSim::FState::FGPUTimingSlot* FBoidsGPUSim::FState::GetFreeTimingSlot()
{
    if (!TimingQueryPool.IsValid() || TimingSlots.Num() == 0)
    {
        return nullptr;
    }

    for (int32 Offset = 0; Offset < NumTimingSlots; ++Offset)
    {
        const int32 Index = (NextTimingSlot + Offset) % NumTimingSlots;
        FGPUTimingSlot& Slot = TimingSlots[Index];
        if (Slot.bPending)
        {
            continue;
        }

        if (!Slot.StartQuery.IsValid())
        {
            Slot.StartQuery = TimingQueryPool->AllocateQuery();
            Slot.EndQuery = TimingQueryPool->AllocateQuery();
        }
        NextTimingSlot = (Index + 1) % NumTimingSlots;
        return &Slot;
    }

    return nullptr;
}

bool FBoidsGPUSim::FState::ConsumeGPUTimeMs(double& OutTimeMs)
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

void FBoidsGPUSim::FState::PollReadbacks()
{
    for (FReadbackSlot& Slot : Readbacks)
    {
        if (!Slot.bPending || !Slot.Readback.IsValid() || !Slot.Readback->IsReady())
        {
            continue;
        }

        if (Slot.Generation == Generation && NumBoids > 0)
        {
            const uint32 NumBytes = NumBoids * static_cast<uint32>(sizeof(FBoidGPUData));
            if (void* Data = Slot.Readback->Lock(NumBytes))
            {
                TArray<FBoidGPUData> Copy;
                Copy.SetNumUninitialized(static_cast<int32>(NumBoids));
                FMemory::Memcpy(Copy.GetData(), Data, NumBytes);
                Slot.Readback->Unlock();

                FScopeLock Lock(&LatestMutex);
                Latest = MoveTemp(Copy);
                bHasNewData = true;
            }
        }

        Slot.bPending = false;
    }
}

void FBoidsGPUSim::FState::RunFrame(FRHICommandListImmediate& RHICmdList, const FBoidsSimParams& Params)
{
    if (NumBoids == 0 || Params.BoidCount != NumBoids
        || !StateBuffers[ReadIndex].IsValid() || !StateBuffers[WriteIndex].IsValid())
    {
        return;
    }

    PollReadbacks();
    PollGPUTimings();

    FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("BoidsSim"));

    // Persistent ping-pong state buffers: read from one, write directly into
    // the next, then swap. No per-frame transient state buffer allocation.
    FRDGBufferRef InBuffer = GraphBuilder.RegisterExternalBuffer(StateBuffers[ReadIndex]);
    FRDGBufferRef OutBuffer = GraphBuilder.RegisterExternalBuffer(StateBuffers[WriteIndex]);

    const uint32 GridCellCount = FMath::Max(1u, Params.GridCellCount);
    const uint32 GridSize = FMath::Max(1u, Params.GridSize);
    const uint32 ScanBlockCount = (GridCellCount + 255u) / 256u;

    FRDGBufferRef CellStartsBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), GridCellCount + 1u),
        TEXT("Boids.GridCellStarts"));
    FRDGBufferRef CursorsBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), GridCellCount),
        TEXT("Boids.GridCursors"));
    FRDGBufferRef BlockTotalsBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), ScanBlockCount),
        TEXT("Boids.GridBlockTotals"));
    FRDGBufferRef SortedIndicesBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumBoids),
        TEXT("Boids.GridSortedIndices"));
    FRDGBufferRef SortedBoidsBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(FBoidGPUData), NumBoids),
        TEXT("Boids.GridSortedBoids"));

    {
        FBoidsGridClearCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridClearCS::FParameters>();
        PassParameters->GridCellCount = GridCellCount;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->Cursors = GraphBuilder.CreateUAV(CursorsBuffer);

        TShaderMapRef<FBoidsGridClearCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridClear"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(GridCellCount + 1u), 256));
    }

    {
        FBoidsGridCountCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridCountCS::FParameters>();
        PassParameters->BoidCount = NumBoids;
        PassParameters->GridSize = GridSize;
        PassParameters->GridCellSize = Params.GridCellSize;
        PassParameters->GridMin = Params.GridMin;
        PassParameters->InBoids = GraphBuilder.CreateSRV(InBuffer);
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);

        TShaderMapRef<FBoidsGridCountCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridCount"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(NumBoids), 256));
    }

    {
        FBoidsGridScanBlocksCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScanBlocksCS::FParameters>();
        PassParameters->GridCellCount = GridCellCount;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->BlockTotals = GraphBuilder.CreateUAV(BlockTotalsBuffer);

        TShaderMapRef<FBoidsGridScanBlocksCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridScanBlocks"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(GridCellCount), 256));
    }

    {
        FBoidsGridScanBlockTotalsCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScanBlockTotalsCS::FParameters>();
        PassParameters->GridCellCount = GridCellCount;
        PassParameters->BlockTotals = GraphBuilder.CreateUAV(BlockTotalsBuffer);

        TShaderMapRef<FBoidsGridScanBlockTotalsCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridScanBlockTotals"),
            Shader,
            PassParameters,
            FIntVector(1, 1, 1));
    }

    {
        FBoidsGridAddOffsetsCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridAddOffsetsCS::FParameters>();
        PassParameters->GridCellCount = GridCellCount;
        PassParameters->BoidCount = NumBoids;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->BlockTotalsSRV = GraphBuilder.CreateSRV(BlockTotalsBuffer);

        TShaderMapRef<FBoidsGridAddOffsetsCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridAddOffsets"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(GridCellCount), 256));
    }

    {
        FBoidsGridScatterCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScatterCS::FParameters>();
        PassParameters->BoidCount = NumBoids;
        PassParameters->GridSize = GridSize;
        PassParameters->GridCellSize = Params.GridCellSize;
        PassParameters->GridMin = Params.GridMin;
        PassParameters->InBoids = GraphBuilder.CreateSRV(InBuffer);
        PassParameters->CellStartsSRV = GraphBuilder.CreateSRV(CellStartsBuffer);
        PassParameters->Cursors = GraphBuilder.CreateUAV(CursorsBuffer);
        PassParameters->SortedIndices = GraphBuilder.CreateUAV(SortedIndicesBuffer);
        PassParameters->SortedBoids = GraphBuilder.CreateUAV(SortedBoidsBuffer);

        TShaderMapRef<FBoidsGridScatterCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridScatter"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(NumBoids), 256));
    }

    {
        FBoidsGridComputeCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridComputeCS::FParameters>();
        PassParameters->BoidCount = Params.BoidCount;
        PassParameters->FrameIndex = Params.FrameIndex;
        PassParameters->DeltaTime = Params.DeltaTime;
        PassParameters->Extent = Params.Extent;
        PassParameters->VMin = Params.VMin;
        PassParameters->VMax = Params.VMax;
        PassParameters->SqrNeighbourDistance = Params.SqrNeighbourDistance;
        PassParameters->SqrEdgeBuffer = Params.SqrEdgeBuffer;
        PassParameters->SeparationWeight = Params.SeparationWeight;
        PassParameters->AlignmentWeight = Params.AlignmentWeight;
        PassParameters->CohesionWeight = Params.CohesionWeight;
        PassParameters->GridSize = GridSize;
        PassParameters->GridCellSize = Params.GridCellSize;
        PassParameters->GridMin = Params.GridMin;
        PassParameters->InBoids = GraphBuilder.CreateSRV(InBuffer);
        PassParameters->CellStartsSRV = GraphBuilder.CreateSRV(CellStartsBuffer);
        PassParameters->SortedIndicesSRV = GraphBuilder.CreateSRV(SortedIndicesBuffer);
        PassParameters->SortedBoidsSRV = GraphBuilder.CreateSRV(SortedBoidsBuffer);
        PassParameters->OutBoids = GraphBuilder.CreateUAV(OutBuffer);

        TShaderMapRef<FBoidsGridComputeCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridCompute"),
            ComputeShader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(NumBoids), 256));
    }

    // Read back the new state if a slot is free. If all slots are busy we skip
    // one frame of rendering rather than stalling.
    FReadbackSlot* FreeSlot = nullptr;
    for (FReadbackSlot& Slot : Readbacks)
    {
        if (!Slot.bPending)
        {
            FreeSlot = &Slot;
            break;
        }
    }

    if (FreeSlot)
    {
        if (!FreeSlot->Readback.IsValid())
        {
            FreeSlot->Readback = MakeUnique<FRHIGPUBufferReadback>(TEXT("Boids.StateReadback"));
        }

        FreeSlot->bPending = true;
        FreeSlot->Generation = Generation;
        AddEnqueueCopyPass(
            GraphBuilder,
            FreeSlot->Readback.Get(),
            OutBuffer,
            NumBoids * static_cast<uint32>(sizeof(FBoidGPUData)));
    }

    if (FGPUTimingSlot* TimingSlot = GetFreeTimingSlot())
    {
        RHICmdList.EndRenderQuery(TimingSlot->StartQuery.GetQuery());
        GraphBuilder.Execute();
        RHICmdList.EndRenderQuery(TimingSlot->EndQuery.GetQuery());
        TimingSlot->Fence = RHICmdList.RHIThreadFence();
        TimingSlot->bPending = true;
    }
    else
    {
        GraphBuilder.Execute();
    }

    ReadIndex = WriteIndex;
    WriteIndex = (WriteIndex + 1) % NumStateBuffers;
}

void FBoidsGPUSim::FState::ReleaseResources()
{
    ResetGPUTimings();
    Readbacks.Reset();

    for (TRefCountPtr<FRDGPooledBuffer>& Buffer : StateBuffers)
    {
        Buffer = nullptr;
    }

    {
        FScopeLock Lock(&LatestMutex);
        Latest.Reset();
        bHasNewData = false;
    }

    NumBoids = 0;
}

FBoidsGPUSim::~FBoidsGPUSim()
{
    Release();
}

void FBoidsGPUSim::Initialize(uint32 InNumBoids, const TArray<FBoidGPUData>& InitialStates)
{
    check(static_cast<uint32>(InitialStates.Num()) == InNumBoids);

    if (!State.IsValid())
    {
        State = MakeShared<FState>();
    }

    TSharedPtr<FState> StateCapture = State;
    TArray<FBoidGPUData> InitialStatesCopy = InitialStates;

    ENQUEUE_RENDER_COMMAND(BoidsGPUInit)(
        [StateCapture, InitialStatesCopy = MoveTemp(InitialStatesCopy)](FRHICommandListImmediate& RHICmdList)
        {
            StateCapture->CreateResources(RHICmdList, InitialStatesCopy, /*bIsReset=*/false);
        });
}

void FBoidsGPUSim::Reset(uint32 InNumBoids, const TArray<FBoidGPUData>& InitialStates)
{
    check(static_cast<uint32>(InitialStates.Num()) == InNumBoids);

    if (!State.IsValid())
    {
        Initialize(InNumBoids, InitialStates);
        return;
    }

    TSharedPtr<FState> StateCapture = State;
    TArray<FBoidGPUData> InitialStatesCopy = InitialStates;

    ENQUEUE_RENDER_COMMAND(BoidsGPUReset)(
        [StateCapture, InitialStatesCopy = MoveTemp(InitialStatesCopy)](FRHICommandListImmediate& RHICmdList)
        {
            StateCapture->CreateResources(RHICmdList, InitialStatesCopy, /*bIsReset=*/true);
        });
}

void FBoidsGPUSim::EnqueueFrame(const FBoidsSimParams& Params)
{
    if (!State.IsValid())
    {
        return;
    }

    TSharedPtr<FState> StateCapture = State;

    ENQUEUE_RENDER_COMMAND(BoidsGPUFrame)(
        [StateCapture, Params](FRHICommandListImmediate& RHICmdList)
        {
            StateCapture->RunFrame(RHICmdList, Params);
        });
}

bool FBoidsGPUSim::ConsumeGPUTimeMs(double& OutTimeMs)
{
    if (!State.IsValid())
    {
        return false;
    }

    return State->ConsumeGPUTimeMs(OutTimeMs);
}

bool FBoidsGPUSim::ConsumeReadback(TArray<FBoidGPUData>& OutStates)
{
    if (!State.IsValid())
    {
        return false;
    }

    FScopeLock Lock(&State->LatestMutex);
    if (!State->bHasNewData)
    {
        return false;
    }

    OutStates = MoveTemp(State->Latest);
    State->bHasNewData = false;
    return true;
}

void FBoidsGPUSim::Release()
{
    if (!State.IsValid())
    {
        return;
    }

    TSharedPtr<FState> StateCapture = State;
    State.Reset();

    if (IsInRenderingThread())
    {
        StateCapture->ReleaseResources();
        return;
    }

    ENQUEUE_RENDER_COMMAND(BoidsGPURelease)(
        [StateCapture](FRHICommandListImmediate& RHICmdList)
        {
            // Last reference is released on the render thread.
            StateCapture->ReleaseResources();
        });
}
