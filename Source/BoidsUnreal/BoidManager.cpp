#include "BoidManager.h"
#include "BoidsCPUSim.h"

#include "BoidsInstancedVisualizer.h"
#include "BoidsGPUSim.h"
#include "BoidsWorld.h"
#include "BoidsSettings.h"
#include "Components/BrushComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Array.h"
#include "DrawDebugHelpers.h"
#include "DynamicRHI.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Math/Color.h"
#include "Math/MathFwd.h"
#include "Math/Vector.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

DECLARE_STATS_GROUP(TEXT("BoidsStats"), STATGROUP_Boids, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("GPUTotal"), STAT_GPUTotal, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("GPUBoid"), STAT_GPUBoid, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("CPUBoids"), STAT_CPUBoids, STATGROUP_Boids);

DECLARE_STATS_GROUP(TEXT("BoidsDetail"), STATGROUP_BoidsDetail, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("BoidManagerTick"), STAT_BoidManagerTick, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("GPUComputeUpdate"), STAT_GPUComputeUpdate, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("VisualizerUpdate"), STAT_VisualizerUpdate, STATGROUP_BoidsDetail);

static TAutoConsoleVariable<int32> CVarBoidsWorkModeOverride(
    TEXT("Boids.WorkModeOverride"),
    -1,
    TEXT("Overrides the work mode from DA_BoidsSettings. -1 uses the asset; values match EBoidsWorkMode."),
    ECVF_Default);

namespace
{
    bool BuildRuntimeConfig(const UBoidsSettings& Settings, FBoidsRuntimeConfig& OutConfig)
    {
        if(Settings.NeighbourDistanceCheck <= 0.f)
        {
            return false;
        }

        OutConfig = FBoidsRuntimeConfig();
        OutConfig.VMin = Settings.VMin;
        OutConfig.VMax = Settings.VMax;
        OutConfig.NeighbourDistanceCheck = Settings.NeighbourDistanceCheck;
        OutConfig.SqrNeighbourDistanceCheck = Settings.NeighbourDistanceCheck * Settings.NeighbourDistanceCheck;
        OutConfig.WorldEdgeBuffer = Settings.WorldEdgeBuffer;
        OutConfig.SqrWorldEdgeBuffer = Settings.WorldEdgeBuffer * Settings.WorldEdgeBuffer;
        OutConfig.SeparationWeight = Settings.SeparationWeight;
        OutConfig.AlignmentWeight = Settings.AlignmentWeight;
        OutConfig.CohesionWeight = Settings.CohesionWeight;
        OutConfig.BoidsToSpawn = Settings.BoidsToSpawn;
        OutConfig.BoidClassToSpawn = Settings.BoidClassToSpawn;
        OutConfig.WorkMode = Settings.WorkMode;
        OutConfig.bShowSpatialPartition = Settings.bShowSpatialPartition;
        return true;
    }
}

void UBoidManager::Initialize(FSubsystemCollectionBase &Collection)
{
    Super::Initialize(Collection);
    UWorld* World = GetWorld();
    if (!World || !World->IsGameWorld())
    {
        return;
    }
}

void UBoidManager::OnWorldBeginPlay(UWorld& InWorld)
{
    UBoidsSettings* Settings = LoadObject<UBoidsSettings>(nullptr, TEXT("/Game/DA_BoidsSettings.DA_BoidsSettings"));
    if(Settings)
    {
        CachedSettings = Settings;
        Settings->OnSaved.AddUObject(this, &UBoidManager::ApplySettings);
        ApplySettings(Settings);
    }
    Super::OnWorldBeginPlay(InWorld);
}

void UBoidManager::Deinitialize()
{
    DestroyAllCPUBoids();
    StopGPUComputeSimulation();
    if(Visualizer)
    {
        Visualizer->Destroy();
        Visualizer = nullptr;
    }
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_BoidManagerTick);

    SET_CYCLE_COUNTER(STAT_GPUBoid, 0);
    SET_CYCLE_COUNTER(STAT_CPUBoids, 0);
    const double NowSeconds = FPlatformTime::Seconds();
    LastFrameStats.FrameMs = LastFrameStatsTimeSeconds > 0.0
        ? (NowSeconds - LastFrameStatsTimeSeconds) * 1000.0
        : 0.0;
    LastFrameStatsTimeSeconds = NowSeconds;
    LastFrameStats.GPUBoidMs = 0.0;
    LastFrameStats.CPUBoidsMs = 0.0;
    LastFrameStats.GPUTotalMs = 0.0;

    Super::Tick(DeltaTime);

    // Console-driven mode switch, convenient for headless benchmark runs.
    if(CachedSettings)
    {
        const int32 WorkModeOverride = CVarBoidsWorkModeOverride.GetValueOnGameThread();
        const EBoidsWorkMode RequestedMode = static_cast<EBoidsWorkMode>(
            FMath::Clamp(WorkModeOverride, 0, static_cast<int32>(EBoidsWorkMode::GPUCompute)));
        if(WorkModeOverride >= 0 && RequestedMode != RuntimeConfig.WorkMode)
        {
            ApplySettings(CachedSettings);
        }
    }

    if(!WorldBoundaries)
    {
        return;
    }

    RefreshWorldBounds();

    const uint32 GPUFrameCycles = RHIGetGPUFrameCycles();
    SET_CYCLE_COUNTER(STAT_GPUTotal, GPUFrameCycles);
    LastFrameStats.GPUTotalMs = static_cast<double>(GPUFrameCycles) * FPlatformTime::GetSecondsPerCycle() * 1000.0;

    const uint64 CPUBoidsStartCycles = FPlatformTime::Cycles64();
    auto FinishCPUBoids = [this, CPUBoidsStartCycles]()
    {
        const uint64 CPUBoidsCycles = FPlatformTime::Cycles64() - CPUBoidsStartCycles;
        LastFrameStats.CPUBoidsMs = static_cast<double>(CPUBoidsCycles) * FPlatformTime::GetSecondsPerCycle64() * 1000.0;
        SET_CYCLE_COUNTER(STAT_CPUBoids, static_cast<int64>(CPUBoidsCycles));
    };

    if(RuntimeConfig.WorkMode == EBoidsWorkMode::GPUCompute)
    {
        if(!GPUComputeSim.IsValid())
        {
            StartGPUComputeSimulation();
        }

        if(!GPUComputeSim.IsValid())
        {
            FinishCPUBoids();
            return;
        }

        // A moved/rescaled volume or a spawn-count change invalidates both the
        // state buffers and the instance transforms. Rebuild from scratch.
        if(GPUComputeLastBoidCount != RuntimeConfig.BoidsToSpawn || !GPUComputeLastBounds.Equals(CachedWorldBounds))
        {
            StopGPUComputeSimulation();
            StartGPUComputeSimulation();
            FinishCPUBoids();
            return;
        }

        {
            SCOPE_CYCLE_COUNTER(STAT_GPUComputeUpdate);
            GPUComputeSim->EnqueueFrame(BuildGPUComputeParams(DeltaTime));
        }

        double GPUTimeMs = 0.0;
        if(GPUComputeSim->ConsumeGPUTimeMs(GPUTimeMs))
        {
            GPUComputeLastTimeMs = GPUTimeMs;
        }
        SET_CYCLE_COUNTER(STAT_GPUBoid,
            static_cast<int64>((GPUComputeLastTimeMs / 1000.0) / FPlatformTime::GetSecondsPerCycle64()));
        LastFrameStats.GPUBoidMs = GPUComputeLastTimeMs;

        if(GPUComputeSim->ConsumeReadback(GPUComputeStates))
        {
            SCOPE_CYCLE_COUNTER(STAT_VisualizerUpdate);
            if(Visualizer)
            {
                Visualizer->UpdateFromGPUStates(GPUComputeStates, CachedWorldCenter);
            }
        }

        FinishCPUBoids();
        return;
    }

    SyncCPUSimulationParameters();
    CPUSimulation.Step(RuntimeConfig.WorkMode, DeltaTime);

    {
        SCOPE_CYCLE_COUNTER(STAT_VisualizerUpdate);
        if(Visualizer)
        {
            Visualizer->UpdateFromWorldStates(
                CPUSimulation.GetPositions(), CPUSimulation.GetVelocities());
        }
    }

    FinishCPUBoids();

    if(RuntimeConfig.bShowSpatialPartition)
    {
        DrawGridDebug();
    }

}

TStatId UBoidManager::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UBoidManager, STATGROUP_Tickables);
}

// Deprecated legacy actor registration kept for compatibility with ABoid callers.
void UBoidManager::AddBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Add(MakeWeakObjectPtr(InBoid));
}

// Deprecated legacy actor unregistration kept for compatibility with ABoid callers.
void UBoidManager::RemoveBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Remove(InBoid);
}

void UBoidManager::RefreshWorldBounds()
{
    if(!WorldBoundaries)
    {
        CachedWorldBounds = FBox(ForceInit);
        CachedWorldCenter = FVector::ZeroVector;
        return;
    }

    // Single source of truth for every mode (CPU grid, boundary pull and GPU).
    CachedWorldBounds = WorldBoundaries->GetComponentsBoundingBox();
    if(!CachedWorldBounds.IsValid)
    {
        if(UBrushComponent* Brush = WorldBoundaries->GetBrushComponent())
        {
            CachedWorldBounds = Brush->Bounds.GetBox();
        }
    }

    CachedWorldCenter = CachedWorldBounds.IsValid
        ? CachedWorldBounds.GetCenter()
        : WorldBoundaries->GetActorLocation();
}


void UBoidManager::DrawGridDebug()
{
    const FFlatSpatialGrid& SimFlatGrid = CPUSimulation.GetFlatGrid();
    const TArray<TArray<int32>>& SimSpatialPartition = CPUSimulation.GetSpatialPartition();

    if(!WorldBoundaries)
    {
        return;
    }

    if(RuntimeConfig.WorkMode == EBoidsWorkMode::FlatGrid || RuntimeConfig.WorkMode == EBoidsWorkMode::FlatGridParallel)
    {
        const float HalfCell = SimFlatGrid.GetCellSize() * 0.5f;
        for(int32 i = 0; i < SimFlatGrid.GetCellCount(); ++i)
        {
            int32 Begin = 0;
            int32 End = 0;
            SimFlatGrid.CellRange(i, Begin, End);
            const FColor Color = Begin == End ? FColor::Red : FColor::Green;
            DrawDebugBox(GetWorld(), SimFlatGrid.GetCellCenter(i), FVector(HalfCell),
                Color, false, -1.f);
        }
        return;
    }

    if(RuntimeConfig.WorkMode != EBoidsWorkMode::SpatialParition)
    {
        return;
    }

    const FBox Bounds = CachedWorldBounds.IsValid
        ? CachedWorldBounds
        : WorldBoundaries->GetBrushComponent()->Bounds.GetBox();
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(RuntimeConfig.NeighbourDistanceCheck));
    const int32 GridSize = FMath::Max(1, FMath::CeilToInt32((2 * Bounds.GetExtent().GetMax()) / CellSize));
    if(SimSpatialPartition.Num() != GridSize * GridSize * GridSize)
    {
        return;
    }

    for(int32 i = 0; i < SimSpatialPartition.Num(); ++i)
    {
        const int32 Y = i / (GridSize * GridSize);
        const int32 X = (i / GridSize) % GridSize;
        const int32 Z = i % GridSize;
        FVector Center = FVector(X + 0.5, Y + 0.5, Z + 0.5) * CellSize;
        Center += Bounds.Min;
        const FColor Color = SimSpatialPartition[i].IsEmpty() ? FColor::Red : FColor::Green;
        DrawDebugBox(GetWorld(), Center, FVector(CellSize * 0.5f),
            Color, false, -1.f);
    }
}

void UBoidManager::SyncCPUSimulationParameters()
{
    FBoidsCPUSim::FParameters Parameters;
    Parameters.WorldBounds = CachedWorldBounds;
    Parameters.WorldCenter = CachedWorldCenter;
    Parameters.VMin = RuntimeConfig.VMin;
    Parameters.VMax = RuntimeConfig.VMax;
    Parameters.NeighbourDistanceCheck = RuntimeConfig.NeighbourDistanceCheck;
    Parameters.SqrNeighbourDistanceCheck = RuntimeConfig.SqrNeighbourDistanceCheck;
    Parameters.SqrWorldEdgeBuffer = RuntimeConfig.SqrWorldEdgeBuffer;
    Parameters.SeparationWeight = RuntimeConfig.SeparationWeight;
    Parameters.AlignmentWeight = RuntimeConfig.AlignmentWeight;
    Parameters.CohesionWeight = RuntimeConfig.CohesionWeight;
    Parameters.bHasWorldBoundaries = WorldBoundaries != nullptr;
    if(WorldBoundaries)
    {
        if(UBrushComponent* Brush = WorldBoundaries->GetBrushComponent())
        {
            Parameters.FallbackBounds = Brush->Bounds.GetBox();
        }
    }
    CPUSimulation.SetParameters(Parameters);
}

void UBoidManager::StartGPUComputeSimulation()
{
    if(GPUComputeSim.IsValid())
    {
        return;
    }

    if(!WorldBoundaries || RuntimeConfig.BoidsToSpawn <= 0)
    {
        return;
    }

    RefreshWorldBounds();
    if(!CachedWorldBounds.IsValid)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: world bounds are invalid; GPU compute disabled."));
        return;
    }

    UWorld* World = GetWorld();
    if(!World)
    {
        return;
    }

    const FBoidVisualInfo VisualInfo = ABoidsInstancedVisualizer::ResolveVisualInfo(RuntimeConfig.BoidClassToSpawn.Get());

    if(!VisualInfo.Mesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: no mesh available for the GPU compute boids."));
        return;
    }

    UE_LOG(LogTemp, Display,
        TEXT("BoidsSettings: GPU compute visual mesh '%s', material '%s', scale %s, orientation %s."),
        *GetNameSafe(VisualInfo.Mesh),
        *GetNameSafe(VisualInfo.Material),
        *VisualInfo.MeshScale.ToString(),
        *VisualInfo.MeshOrientation.Rotator().ToString());

    if(!Visualizer)
    {
        Visualizer = World->SpawnActor<ABoidsInstancedVisualizer>();
        if(!Visualizer)
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: failed to spawn the visualizer."));
            return;
        }
    }

    const FVector Center = CachedWorldBounds.GetCenter();
    GPUComputeStates.SetNumUninitialized(RuntimeConfig.BoidsToSpawn);

    for(int32 Index = 0; Index < RuntimeConfig.BoidsToSpawn; ++Index)
    {
        const FVector Position = FMath::RandPointInBox(CachedWorldBounds);
        const FVector Velocity = FMath::VRand() * RuntimeConfig.VMin;

        FBoidGPUData& State = GPUComputeStates[Index];
        State.Position = FVector4f(
            static_cast<float>(Position.X - Center.X),
            static_cast<float>(Position.Y - Center.Y),
            static_cast<float>(Position.Z - Center.Z),
            1.f);
        State.Velocity = FVector4f(
            static_cast<float>(Velocity.X),
            static_cast<float>(Velocity.Y),
            static_cast<float>(Velocity.Z),
            0.f);
    }

    GPUComputeFrameIndex = 0;
    GPUComputeSim = MakeShared<FBoidsGPUSim>();
    GPUComputeSim->Initialize(static_cast<uint32>(RuntimeConfig.BoidsToSpawn), GPUComputeStates);
    Visualizer->InitializeFromGPUStates(VisualInfo, GPUComputeStates, Center);

    GPUComputeLastBoidCount = RuntimeConfig.BoidsToSpawn;
    GPUComputeLastBounds = CachedWorldBounds;

    // Keep the world-boundary volume visible: it is useful to see the box the
    // compute simulation is clamped against.
    WorldBoundaries->SetActorHiddenInGame(false);

    // The volume's visual mesh can be hidden independently of the actor.
    UStaticMeshComponent* BoundaryMesh = WorldBoundaries->FindComponentByClass<UStaticMeshComponent>();
    if(BoundaryMesh)
    {
        BoundaryMesh->SetHiddenInGame(false);
        BoundaryMesh->SetVisibility(true, true);
    }

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: GPU compute simulation started with %d boids."), RuntimeConfig.BoidsToSpawn);
}

void UBoidManager::StopGPUComputeSimulation()
{
    if(GPUComputeSim.IsValid())
    {
        GPUComputeSim->Release();
        GPUComputeSim.Reset();
    }

    if(Visualizer)
    {
        Visualizer->ClearInstances();
    }

    GPUComputeStates.Reset();
    GPUComputeLastTimeMs = 0.0;
    GPUComputeLastBoidCount = INDEX_NONE;
    GPUComputeLastBounds = FBox(ForceInit);
    GPUComputeFrameIndex = 0;

    if(WorldBoundaries)
    {
        WorldBoundaries->SetActorHiddenInGame(false);
    }
}

FBoidsSimParams UBoidManager::BuildGPUComputeParams(float DeltaTime)
{
    FBoidsSimParams Params;

    const FVector Extent = CachedWorldBounds.GetExtent();
    Params.Extent = FVector3f(
        static_cast<float>(Extent.X),
        static_cast<float>(Extent.Y),
        static_cast<float>(Extent.Z));
    Params.VMin = RuntimeConfig.VMin;
    Params.VMax = RuntimeConfig.VMax;
    Params.SqrNeighbourDistance = RuntimeConfig.SqrNeighbourDistanceCheck;
    Params.SqrEdgeBuffer = RuntimeConfig.SqrWorldEdgeBuffer;
    Params.SeparationWeight = RuntimeConfig.SeparationWeight;
    Params.AlignmentWeight = RuntimeConfig.AlignmentWeight;
    Params.CohesionWeight = RuntimeConfig.CohesionWeight;
    Params.DeltaTime = DeltaTime;
    Params.BoidCount = static_cast<uint32>(FMath::Max(0, RuntimeConfig.BoidsToSpawn));
    Params.FrameIndex = GPUComputeFrameIndex++;

    const FBoidsGridConfig GridConfig = FBoidsGridConfig::FromBounds(CachedWorldBounds, RuntimeConfig.NeighbourDistanceCheck);
    Params.GridMin = FVector3f(
        static_cast<float>(-Extent.X),
        static_cast<float>(-Extent.Y),
        static_cast<float>(-Extent.Z));
    Params.GridCellSize = GridConfig.CellSize;
    Params.GridSize = static_cast<uint32>(GridConfig.GridSize);
    Params.GridCellCount = static_cast<uint32>(GridConfig.CellCount);

    if(Params.FrameIndex == 0)
    {
        UE_LOG(LogTemp, Display,
            TEXT("BoidsSettings: GPU compute grid %ux%ux%u, cell size %.1f, %u cells, %u boids."),
            Params.GridSize,
            Params.GridSize,
            Params.GridSize,
            Params.GridCellSize,
            Params.GridCellCount,
            Params.BoidCount);
    }

    return Params;
}

void UBoidManager::DestroyAllCPUBoids()
{
    CPUSimulation.Reset();
    if(Visualizer)
    {
        Visualizer->ClearInstances();
    }

    // Copy first: DestroyActor -> EndPlay -> RemoveBoid mutates Boids.
    TArray<TWeakObjectPtr<ABoid>> BoidsToDestroy = Boids;
    Boids.Reset();

    if(UWorld* World = GetWorld())
    {
        for(const TWeakObjectPtr<ABoid>& WeakBoid : BoidsToDestroy)
        {
            if(ABoid* Boid = WeakBoid.Get())
            {
                World->DestroyActor(Boid);
            }
        }
    }
}

void UBoidManager::EnsureCPUBoidCount()
{
    Boids.RemoveAll([](const TWeakObjectPtr<ABoid>& WeakBoid)
    {
        return !WeakBoid.IsValid();
    });

    if(!CachedWorldBounds.IsValid)
    {
        RefreshWorldBounds();
    }
    if(!CachedWorldBounds.IsValid)
    {
        return;
    }

    UWorld* World = GetWorld();
    if(!World)
    {
        return;
    }

    const int32 TargetCount = FMath::Max(0, RuntimeConfig.BoidsToSpawn);
    CPUSimulation.Resize(TargetCount, CachedWorldBounds, RuntimeConfig.VMin);

    const FBoidVisualInfo VisualInfo = ABoidsInstancedVisualizer::ResolveVisualInfo(RuntimeConfig.BoidClassToSpawn.Get());
    if(TargetCount == 0)
    {
        if(Visualizer)
        {
            Visualizer->ClearInstances();
        }
        return;
    }

    if(!VisualInfo.Mesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: no mesh available for the CPU boids."));
        return;
    }

    if(!Visualizer)
    {
        Visualizer = World->SpawnActor<ABoidsInstancedVisualizer>();
        if(!Visualizer)
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: failed to spawn the visualizer."));
            return;
        }
    }

    Visualizer->InitializeFromWorldStates(
        VisualInfo, CPUSimulation.GetPositions(), CPUSimulation.GetVelocities());
}

bool UBoidManager::ApplySimulationConfig(EBoidsWorkMode InMode, int32 InBoidCount)
{
    if(!WorldBoundaries || InBoidCount <= 0)
    {
        return false;
    }

    const int32 WorkModeOverride = CVarBoidsWorkModeOverride.GetValueOnGameThread();
    RuntimeConfig.WorkMode = WorkModeOverride >= 0
        ? static_cast<EBoidsWorkMode>(FMath::Clamp(WorkModeOverride, 0, static_cast<int32>(EBoidsWorkMode::GPUCompute)))
        : InMode;
    RuntimeConfig.BoidsToSpawn = InBoidCount;
    RuntimeConfig.bShowSpatialPartition = false;

    RefreshWorldBounds();
    if(!CachedWorldBounds.IsValid)
    {
        return false;
    }

    StopGPUComputeSimulation();
    DestroyAllCPUBoids();

    if(RuntimeConfig.WorkMode == EBoidsWorkMode::GPUCompute)
    {
        StartGPUComputeSimulation();
    }
    else
    {
        EnsureCPUBoidCount();
    }

    return IsSimulationReady();
}

bool UBoidManager::IsSimulationReady() const
{
    if(!WorldBoundaries || !CachedWorldBounds.IsValid)
    {
        return false;
    }

    if(RuntimeConfig.WorkMode == EBoidsWorkMode::GPUCompute)
    {
        return GPUComputeSim.IsValid() && GPUComputeStates.Num() == RuntimeConfig.BoidsToSpawn && Visualizer != nullptr;
    }

    return CPUSimulation.Num() == RuntimeConfig.BoidsToSpawn && Visualizer != nullptr;
}

FString UBoidManager::GetActiveSimulationName() const
{
    if(const UEnum* WorkModeEnum = StaticEnum<EBoidsWorkMode>())
    {
        const FText DisplayName = WorkModeEnum->GetDisplayNameTextByValue(
            static_cast<int64>(RuntimeConfig.WorkMode));
        if(!DisplayName.IsEmpty())
        {
            return DisplayName.ToString();
        }

        return WorkModeEnum->GetNameStringByValue(static_cast<int64>(RuntimeConfig.WorkMode));
    }

    return TEXT("Unknown");
}

int32 UBoidManager::GetSimulatedBoidCount() const
{
    if(RuntimeConfig.WorkMode == EBoidsWorkMode::GPUCompute)
    {
        return GPUComputeSim.IsValid() ? GPUComputeStates.Num() : 0;
    }

    return CPUSimulation.Num();
}

void UBoidManager::ApplySettings(UBoidsSettings* Settings)
{
    if(!Settings)
    {
        return;
    }

    FBoidsRuntimeConfig NewConfig;
    if(!BuildRuntimeConfig(*Settings, NewConfig))
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: RuntimeConfig.NeighbourDistanceCheck must be positive; ignoring settings update."));
        return;
    }

    WorldBoundaries = Settings->WorldBoundaries.LoadSynchronous();
    if(!WorldBoundaries)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: WorldBoundaries could not be loaded; boid simulation disabled."));
        return;
    }

    RuntimeConfig = NewConfig;
    RefreshWorldBounds();

    const int32 WorkModeOverride = CVarBoidsWorkModeOverride.GetValueOnGameThread();
    if(WorkModeOverride >= 0)
    {
        RuntimeConfig.WorkMode = static_cast<EBoidsWorkMode>(
            FMath::Clamp(WorkModeOverride, 0, static_cast<int32>(EBoidsWorkMode::GPUCompute)));
    }

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: work mode %d (%s)"),
        static_cast<int32>(RuntimeConfig.WorkMode), WorkModeOverride >= 0 ? TEXT("override") : TEXT("asset"));

    if(RuntimeConfig.WorkMode == EBoidsWorkMode::GPUCompute)
    {
        DestroyAllCPUBoids();
        StartGPUComputeSimulation();
    }
    else
    {
        StopGPUComputeSimulation();
        EnsureCPUBoidCount();
    }
}
