#include "BoidsGPUSim.h"

#include "BoidsSimShaders.h"
#include "BoidsGPUTimer.h"
#include "DynamicRHI.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphResources.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "RHIGlobals.h"

namespace
{
    struct FBoidsGridDispatchParams
    {
        uint32 BoidCount = 0;
        uint32 GridSize = 1;
        float GridCellSize = 1.f;
        FVector3f GridMin = FVector3f::ZeroVector;
        uint32 GridCellCount = 1;
        uint32 ScanBlockCount = 1;
    };

    FBoidsGridDispatchParams MakeGridDispatchParams(const FBoidsSimParams& Params, uint32 InNumBoids)
    {
        FBoidsGridDispatchParams Grid;
        Grid.BoidCount = InNumBoids;
        Grid.GridSize = FMath::Max(1u, Params.GridSize);
        Grid.GridCellSize = Params.GridCellSize;
        Grid.GridMin = Params.GridMin;
        Grid.GridCellCount = FMath::Max(1u, Params.GridCellCount);
        Grid.ScanBlockCount = (Grid.GridCellCount + 255u) / 256u;
        return Grid;
    }

    void FillGridLookupParameters(FBoidsGridCountCS::FParameters& Out, const FBoidsGridDispatchParams& Grid)
    {
        Out.BoidCount = Grid.BoidCount;
        Out.GridSize = Grid.GridSize;
        Out.GridCellSize = Grid.GridCellSize;
        Out.GridMin = Grid.GridMin;
    }

    void FillGridLookupParameters(FBoidsGridScatterCS::FParameters& Out, const FBoidsGridDispatchParams& Grid)
    {
        Out.BoidCount = Grid.BoidCount;
        Out.GridSize = Grid.GridSize;
        Out.GridCellSize = Grid.GridCellSize;
        Out.GridMin = Grid.GridMin;
    }

    void FillGridSimulationParameters(FBoidsGridComputeCS::FParameters& Out, const FBoidsSimParams& Params, const FBoidsGridDispatchParams& Grid)
    {
        Out.BoidCount = Params.BoidCount;
        Out.FrameIndex = Params.FrameIndex;
        Out.DeltaTime = Params.DeltaTime;
        Out.Extent = Params.Extent;
        Out.VMin = Params.VMin;
        Out.VMax = Params.VMax;
        Out.SqrNeighbourDistance = Params.SqrNeighbourDistance;
        Out.SqrEdgeBuffer = Params.SqrEdgeBuffer;
        Out.SeparationWeight = Params.SeparationWeight;
        Out.AlignmentWeight = Params.AlignmentWeight;
        Out.CohesionWeight = Params.CohesionWeight;
        Out.GridSize = Grid.GridSize;
        Out.GridCellSize = Grid.GridCellSize;
        Out.GridMin = Grid.GridMin;
    }
}

struct FBoidsGPUSim::FState
{
    static constexpr int32 NumStateBuffers = 3;
    static constexpr int32 NumReadbackBuffers = 3;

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

    FBoidsGPUTimer GPUTimer;

    /** Persistent spatial-grid buffers reused across frames. */
    TRefCountPtr<FRDGPooledBuffer> GridCellStartsBuffer;
    TRefCountPtr<FRDGPooledBuffer> GridCursorsBuffer;
    TRefCountPtr<FRDGPooledBuffer> GridBlockTotalsBuffer;
    TRefCountPtr<FRDGPooledBuffer> GridSortedIndicesBuffer;
    TRefCountPtr<FRDGPooledBuffer> GridSortedBoidsBuffer;
    uint32 GridBufferCellCount = 0;
    uint32 GridBufferBoidCount = 0;

    void CreateResources(FRHICommandListImmediate& RHICmdList, const TArray<FBoidGPUData>& InitialStates, bool bIsReset);
    void RunFrame(FRHICommandListImmediate& RHICmdList, const FBoidsSimParams& Params);
    void PollReadbacks();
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

    GPUTimer.Initialize();

    // Drop pending readbacks and previous state. RHI resources are ref-counted,
    // so copies already in flight keep their staging buffers alive.
    Readbacks.Reset();
    Readbacks.SetNum(NumReadbackBuffers);

    for (TRefCountPtr<FRDGPooledBuffer>& Buffer : StateBuffers)
    {
        Buffer = nullptr;
    }

    GridCellStartsBuffer = nullptr;
    GridCursorsBuffer = nullptr;
    GridBlockTotalsBuffer = nullptr;
    GridSortedIndicesBuffer = nullptr;
    GridSortedBoidsBuffer = nullptr;
    GridBufferCellCount = 0;
    GridBufferBoidCount = 0;

    {
        FScopeLock Lock(&LatestMutex);
        Latest.Reset();
        bHasNewData = false;
    }

    if (NumBoids == 0)
    {
        return;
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

    const FBoidsGridDispatchParams Grid = MakeGridDispatchParams(Params, NumBoids);

    FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("BoidsSim"));

    // Persistent ping-pong state buffers: read from one, write directly into
    // the next, then swap. No per-frame transient state buffer allocation.
    FRDGBufferRef InBuffer = GraphBuilder.RegisterExternalBuffer(StateBuffers[ReadIndex]);
    FRDGBufferRef OutBuffer = GraphBuilder.RegisterExternalBuffer(StateBuffers[WriteIndex]);

    // Reuse persistent grid buffers across frames. On the first frame (or if
    // grid/boid counts change), create them in this graph so the passes cause
    // RDG to allocate them, then extract them for reuse next frame.
    const bool bReuseGridBuffers = GridCellStartsBuffer.IsValid()
        && GridCursorsBuffer.IsValid()
        && GridBlockTotalsBuffer.IsValid()
        && GridSortedIndicesBuffer.IsValid()
        && GridSortedBoidsBuffer.IsValid()
        && GridBufferCellCount == Grid.GridCellCount
        && GridBufferBoidCount == NumBoids;

    FRDGBufferRef CellStartsBuffer = nullptr;
    FRDGBufferRef CursorsBuffer = nullptr;
    FRDGBufferRef BlockTotalsBuffer = nullptr;
    FRDGBufferRef SortedIndicesBuffer = nullptr;
    FRDGBufferRef SortedBoidsBuffer = nullptr;

    if(bReuseGridBuffers)
    {
        CellStartsBuffer = GraphBuilder.RegisterExternalBuffer(GridCellStartsBuffer);
        CursorsBuffer = GraphBuilder.RegisterExternalBuffer(GridCursorsBuffer);
        BlockTotalsBuffer = GraphBuilder.RegisterExternalBuffer(GridBlockTotalsBuffer);
        SortedIndicesBuffer = GraphBuilder.RegisterExternalBuffer(GridSortedIndicesBuffer);
        SortedBoidsBuffer = GraphBuilder.RegisterExternalBuffer(GridSortedBoidsBuffer);
    }
    else
    {
        const uint32 ScanBlockCount = FMath::Max(1u, (Grid.GridCellCount + 255u) / 256u);
        FRDGBufferRef NewCellStarts = GraphBuilder.CreateBuffer(
            FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Grid.GridCellCount + 1u),
            TEXT("Boids.GridCellStarts"));
        FRDGBufferRef NewCursors = GraphBuilder.CreateBuffer(
            FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Grid.GridCellCount),
            TEXT("Boids.GridCursors"));
        FRDGBufferRef NewBlockTotals = GraphBuilder.CreateBuffer(
            FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), ScanBlockCount),
            TEXT("Boids.GridBlockTotals"));
        FRDGBufferRef NewSortedIndices = GraphBuilder.CreateBuffer(
            FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumBoids),
            TEXT("Boids.GridSortedIndices"));
        FRDGBufferRef NewSortedBoids = GraphBuilder.CreateBuffer(
            FRDGBufferDesc::CreateStructuredDesc(sizeof(FBoidGPUData), NumBoids),
            TEXT("Boids.GridSortedBoids"));

        CellStartsBuffer = NewCellStarts;
        CursorsBuffer = NewCursors;
        BlockTotalsBuffer = NewBlockTotals;
        SortedIndicesBuffer = NewSortedIndices;
        SortedBoidsBuffer = NewSortedBoids;
        GridBufferCellCount = Grid.GridCellCount;
        GridBufferBoidCount = NumBoids;
    }

    {
        FBoidsGridClearCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridClearCS::FParameters>();
        PassParameters->GridCellCount = Grid.GridCellCount;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->Cursors = GraphBuilder.CreateUAV(CursorsBuffer);

        TShaderMapRef<FBoidsGridClearCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridClear"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.GridCellCount + 1u), 256));
    }

    {
        FBoidsGridCountCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridCountCS::FParameters>();
        FillGridLookupParameters(*PassParameters, Grid);
        PassParameters->InBoids = GraphBuilder.CreateSRV(InBuffer);
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);

        TShaderMapRef<FBoidsGridCountCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridCount"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.BoidCount), 256));
    }

    {
        FBoidsGridScanBlocksCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScanBlocksCS::FParameters>();
        PassParameters->GridCellCount = Grid.GridCellCount;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->BlockTotals = GraphBuilder.CreateUAV(BlockTotalsBuffer);

        TShaderMapRef<FBoidsGridScanBlocksCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridScanBlocks"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.GridCellCount), 256));
    }

    {
        FBoidsGridScanBlockTotalsCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScanBlockTotalsCS::FParameters>();
        PassParameters->GridCellCount = Grid.GridCellCount;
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
        PassParameters->GridCellCount = Grid.GridCellCount;
        PassParameters->BoidCount = Grid.BoidCount;
        PassParameters->CellStarts = GraphBuilder.CreateUAV(CellStartsBuffer);
        PassParameters->BlockTotalsSRV = GraphBuilder.CreateSRV(BlockTotalsBuffer);

        TShaderMapRef<FBoidsGridAddOffsetsCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(
            GraphBuilder,
            RDG_EVENT_NAME("BoidsGridAddOffsets"),
            Shader,
            PassParameters,
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.GridCellCount), 256));
    }

    {
        FBoidsGridScatterCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridScatterCS::FParameters>();
        FillGridLookupParameters(*PassParameters, Grid);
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
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.BoidCount), 256));
    }

    {
        FBoidsGridComputeCS::FParameters* PassParameters =
            GraphBuilder.AllocParameters<FBoidsGridComputeCS::FParameters>();
        FillGridSimulationParameters(*PassParameters, Params, Grid);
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
            FComputeShaderUtils::GetGroupCount(static_cast<int32>(Grid.BoidCount), 256));
    }

    if (!bReuseGridBuffers)
    {
        // Must be queued after the passes above: RDG validates at queue time
        // that the resource has been produced by at least one pass.
        GraphBuilder.QueueBufferExtraction(CellStartsBuffer, &GridCellStartsBuffer);
        GraphBuilder.QueueBufferExtraction(CursorsBuffer, &GridCursorsBuffer);
        GraphBuilder.QueueBufferExtraction(BlockTotalsBuffer, &GridBlockTotalsBuffer);
        GraphBuilder.QueueBufferExtraction(SortedIndicesBuffer, &GridSortedIndicesBuffer);
        GraphBuilder.QueueBufferExtraction(SortedBoidsBuffer, &GridSortedBoidsBuffer);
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

    const int32 TimingSlot = GPUTimer.BeginQuery(RHICmdList);
    GraphBuilder.Execute();
    GPUTimer.EndQuery(RHICmdList, TimingSlot);

    ReadIndex = WriteIndex;
    WriteIndex = (WriteIndex + 1) % NumStateBuffers;
}

void FBoidsGPUSim::FState::ReleaseResources()
{
    GPUTimer.Release();
    Readbacks.Reset();

    for (TRefCountPtr<FRDGPooledBuffer>& Buffer : StateBuffers)
    {
        Buffer = nullptr;
    }

    GridCellStartsBuffer = nullptr;
    GridCursorsBuffer = nullptr;
    GridBlockTotalsBuffer = nullptr;
    GridSortedIndicesBuffer = nullptr;
    GridSortedBoidsBuffer = nullptr;
    GridBufferCellCount = 0;
    GridBufferBoidCount = 0;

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

    return State->GPUTimer.ConsumeLatestMs(OutTimeMs);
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
