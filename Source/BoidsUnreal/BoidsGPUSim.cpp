#include "BoidsGPUSim.h"

#include "BoidsSimShaders.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphResources.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"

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

    FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("BoidsSimInit"));
    FRDGBufferRef InitialBuffer = CreateStructuredBuffer(
        GraphBuilder,
        TEXT("Boids.InitialState"),
        InitialStates);

    GraphBuilder.QueueBufferExtraction(InitialBuffer, &StateBuffers[0]);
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
    if (NumBoids == 0 || Params.BoidCount != NumBoids || !StateBuffers[ReadIndex].IsValid())
    {
        return;
    }

    PollReadbacks();

    FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("BoidsSim"));

    // The read buffer is already persistent; the write buffer is transient and
    // extracted at the end of the graph to become the next read buffer.
    FRDGBufferRef InBuffer = GraphBuilder.RegisterExternalBuffer(StateBuffers[ReadIndex]);
    FRDGBufferRef OutBuffer = GraphBuilder.CreateBuffer(
        FRDGBufferDesc::CreateStructuredDesc(sizeof(FBoidGPUData), NumBoids),
        TEXT("Boids.SimOut"));

    FBoidsSimCS::FParameters* PassParameters = GraphBuilder.AllocParameters<FBoidsSimCS::FParameters>();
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
    PassParameters->InBoids = GraphBuilder.CreateSRV(InBuffer);
    PassParameters->OutBoids = GraphBuilder.CreateUAV(OutBuffer);

    TShaderMapRef<FBoidsSimCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
    FComputeShaderUtils::AddPass(
        GraphBuilder,
        RDG_EVENT_NAME("BoidsSimStep"),
        ComputeShader,
        PassParameters,
        FComputeShaderUtils::GetGroupCount(static_cast<int32>(NumBoids), 64));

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

    GraphBuilder.QueueBufferExtraction(OutBuffer, &StateBuffers[WriteIndex]);
    GraphBuilder.Execute();

    ReadIndex = WriteIndex;
    WriteIndex = (WriteIndex + 1) % NumStateBuffers;
}

void FBoidsGPUSim::FState::ReleaseResources()
{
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
