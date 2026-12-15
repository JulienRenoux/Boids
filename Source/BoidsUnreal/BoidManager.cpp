#include "BoidManager.h"
#include "BoidsCPUSimulation.h"

#include "Async/ParallelFor.h"
#include "BoidsGPUVisualizer.h"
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
        if(WorkModeOverride >= 0 && RequestedMode != WorkMode)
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

    if(WorkMode == EBoidsWorkMode::GPUCompute)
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
        if(GPUComputeLastBoidCount != BoidsToSpawn || !GPUComputeLastBounds.Equals(CachedWorldBounds))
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
            UpdateGPUComputeVisualizer();
        }

        FinishCPUBoids();
        return;
    }

    SyncCPUSimulationParameters();
    CPUSimulation.Step(WorkMode, DeltaTime);

    {
        SCOPE_CYCLE_COUNTER(STAT_VisualizerUpdate);
        UpdateCPUVisualizer();
    }

    FinishCPUBoids();

    if(bShowSpatialPartition)
    {
        DrawGridDebug();
    }

}

TStatId UBoidManager::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UBoidManager, STATGROUP_Tickables);
}

void UBoidManager::AddBoid(TObjectPtr<ABoid> InBoid)
{
    Boids.Add(MakeWeakObjectPtr(InBoid));
}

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

    if(WorkMode == EBoidsWorkMode::FlatGrid || WorkMode == EBoidsWorkMode::FlatGridParallel)
    {
        const float HalfCell = SimFlatGrid.GetCellSize() * 0.5f;
        for(int32 i = 0; i < SimFlatGrid.CellCount; ++i)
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

    if(WorkMode != EBoidsWorkMode::SpatialParition)
    {
        return;
    }

    const FBox Bounds = CachedWorldBounds.IsValid
        ? CachedWorldBounds
        : WorldBoundaries->GetBrushComponent()->Bounds.GetBox();
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(NeighbourDistanceCheck));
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

namespace
{
    /** BP_Boid's visible mesh lives on the SCS component named VisualMesh; the
     *  inherited MeshComponent can be empty, so prefer the named component. */
    const UStaticMeshComponent* FindBoidVisualComponent(const ABoid* BoidCDO)
    {
        if(!BoidCDO)
        {
            return nullptr;
        }

        TArray<UStaticMeshComponent*> MeshComponents;
        BoidCDO->GetComponents<UStaticMeshComponent>(MeshComponents);

        for(const UStaticMeshComponent* Candidate : MeshComponents)
        {
            if(Candidate && Candidate->GetStaticMesh() && Candidate->GetFName() == TEXT("VisualMesh"))
            {
                return Candidate;
            }
        }

        for(const UStaticMeshComponent* Candidate : MeshComponents)
        {
            if(Candidate && Candidate->GetStaticMesh())
            {
                return Candidate;
            }
        }

        if(const UStaticMeshComponent* Fallback = BoidCDO->FindComponentByClass<UStaticMeshComponent>())
        {
            if(Fallback->GetStaticMesh())
            {
                return Fallback;
            }
        }

        return nullptr;
    }

    struct FBoidVisualInfo
    {
        UStaticMesh* Mesh = nullptr;
        UMaterialInterface* Material = nullptr;
        FVector MeshScale = FVector::OneVector;
        FQuat MeshOrientation = FQuat::Identity;
    };

    FBoidVisualInfo ResolveBoidVisualInfo(UClass* BoidClass)
    {
        FBoidVisualInfo Info;
        Info.Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));

        if(BoidClass && BoidClass != ABoid::StaticClass())
        {
            if(const ABoid* BoidCDO = Cast<ABoid>(BoidClass->GetDefaultObject()))
            {
                if(const UStaticMeshComponent* VisualComponent = FindBoidVisualComponent(BoidCDO))
                {
                    Info.Mesh = VisualComponent->GetStaticMesh();
                    Info.MeshScale = VisualComponent->GetRelativeScale3D();
                    Info.MeshOrientation = VisualComponent->GetRelativeTransform().GetRotation();
                    Info.Material = VisualComponent->GetMaterial(0);
                }
            }
        }

        return Info;
    }

}

void UBoidManager::SyncCPUSimulationParameters()
{
    FBoidsCPUSimulation::FParameters Parameters;
    Parameters.WorldBounds = CachedWorldBounds;
    Parameters.WorldCenter = CachedWorldCenter;
    Parameters.VMin = VMin;
    Parameters.VMax = VMax;
    Parameters.NeighbourDistanceCheck = NeighbourDistanceCheck;
    Parameters.SqrNeighbourDistanceCheck = SqrNeighbourDistanceCheck;
    Parameters.SqrWorldEdgeBuffer = SqrWorldEdgeBuffer;
    Parameters.SeparationWeight = SeparationWeight;
    Parameters.AlignmentWeight = AlignmentWeight;
    Parameters.CohesionWeight = CohesionWeight;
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

    if(!WorldBoundaries || BoidsToSpawn <= 0)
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

    // Same visual as the CPU modes: BP_Boid's mesh/material/scale when
    // available, otherwise the engine cone.
    const FBoidVisualInfo VisualInfo = ResolveBoidVisualInfo(BoidClassToSpawn.Get());
    UStaticMesh* Mesh = VisualInfo.Mesh;
    UMaterialInterface* Material = VisualInfo.Material;
    FVector MeshScale = VisualInfo.MeshScale;
    FQuat MeshOrientation = VisualInfo.MeshOrientation;

    if(!Mesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: no mesh available for the GPU compute boids."));
        return;
    }

    UE_LOG(LogTemp, Display,
        TEXT("BoidsSettings: GPU compute visual mesh '%s', material '%s', scale %s, orientation %s."),
        *GetNameSafe(Mesh),
        *GetNameSafe(Material),
        *MeshScale.ToString(),
        *MeshOrientation.Rotator().ToString());

    if(!GPUComputeVisualizer)
    {
        GPUComputeVisualizer = World->SpawnActor<ABoidsGPUVisualizer>();
        if(!GPUComputeVisualizer)
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: failed to spawn the GPU compute visualizer."));
            return;
        }
    }

    const FVector Center = CachedWorldBounds.GetCenter();
    GPUComputeStates.SetNumUninitialized(BoidsToSpawn);
    TArray<FTransform> InitialTransforms;
    InitialTransforms.SetNumUninitialized(BoidsToSpawn);

    for(int32 Index = 0; Index < BoidsToSpawn; ++Index)
    {
        const FVector Position = FMath::RandPointInBox(CachedWorldBounds);
        const FVector Velocity = FMath::VRand() * VMin;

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

        InitialTransforms[Index] = FTransform(
            Velocity.Rotation().Quaternion() * MeshOrientation, Position, MeshScale);
    }

    GPUComputeMeshScale = MeshScale;
    GPUComputeMeshOrientation = MeshOrientation;
    GPUComputeFrameIndex = 0;
    GPUComputeSim = MakeShared<FBoidsGPUSim>();
    GPUComputeSim->Initialize(static_cast<uint32>(BoidsToSpawn), GPUComputeStates);

    GPUComputeVisualizer->InitializeInstances(Mesh, Material, BoidsToSpawn, InitialTransforms);

    GPUComputeLastBoidCount = BoidsToSpawn;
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

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: GPU compute simulation started with %d boids."), BoidsToSpawn);
}

void UBoidManager::StopGPUComputeSimulation()
{
    if(GPUComputeSim.IsValid())
    {
        GPUComputeSim->Release();
        GPUComputeSim.Reset();
    }

    if(GPUComputeVisualizer)
    {
        GPUComputeVisualizer->Destroy();
        GPUComputeVisualizer = nullptr;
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
    Params.VMin = VMin;
    Params.VMax = VMax;
    Params.SqrNeighbourDistance = SqrNeighbourDistanceCheck;
    Params.SqrEdgeBuffer = SqrWorldEdgeBuffer;
    Params.SeparationWeight = SeparationWeight;
    Params.AlignmentWeight = AlignmentWeight;
    Params.CohesionWeight = CohesionWeight;
    Params.DeltaTime = DeltaTime;
    Params.BoidCount = static_cast<uint32>(FMath::Max(0, BoidsToSpawn));
    Params.FrameIndex = GPUComputeFrameIndex++;

    const FVector BoundsSpan = CachedWorldBounds.GetSize();
    const float Span = static_cast<float>(
        FMath::Max3(BoundsSpan.X, BoundsSpan.Y, BoundsSpan.Z));
    float GridCellSize = FMath::Max(NeighbourDistanceCheck, 1.f);
    int32 GridSize = FMath::Max(1, FMath::CeilToInt32(Span / GridCellSize));
    const int32 MaxGridSize = 128;
    if(GridSize > MaxGridSize)
    {
        GridSize = MaxGridSize;
        GridCellSize = FMath::Max(GridCellSize, Span / static_cast<float>(MaxGridSize));
    }

    Params.GridMin = FVector3f(
        static_cast<float>(-Extent.X),
        static_cast<float>(-Extent.Y),
        static_cast<float>(-Extent.Z));
    Params.GridCellSize = GridCellSize;
    Params.GridSize = static_cast<uint32>(GridSize);
    Params.GridCellCount = static_cast<uint32>(GridSize * GridSize * GridSize);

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

void UBoidManager::UpdateGPUComputeVisualizer()
{
    if(!GPUComputeVisualizer || GPUComputeStates.Num() == 0)
    {
        return;
    }

    TArray<FTransform> Transforms;
    Transforms.SetNumUninitialized(GPUComputeStates.Num());

    for(int32 Index = 0; Index < GPUComputeStates.Num(); ++Index)
    {
        const FBoidGPUData& State = GPUComputeStates[Index];
        const FVector Position = CachedWorldCenter + FVector(
            static_cast<double>(State.Position.X),
            static_cast<double>(State.Position.Y),
            static_cast<double>(State.Position.Z));
        const FVector Velocity(
            static_cast<double>(State.Velocity.X),
            static_cast<double>(State.Velocity.Y),
            static_cast<double>(State.Velocity.Z));

        const FVector Direction = Velocity.GetSafeNormal();
        const FQuat Rotation = Direction.IsNearlyZero()
            ? GPUComputeMeshOrientation
            : FRotationMatrix::MakeFromX(Direction).ToQuat() * GPUComputeMeshOrientation;

        Transforms[Index] = FTransform(Rotation, Position, GPUComputeMeshScale);
    }

    GPUComputeVisualizer->UpdateInstances(Transforms);
}

void UBoidManager::UpdateCPUVisualizer()
{
    if(!CPUVisualizer || CPUSimulation.Num() == 0)
    {
        return;
    }

    const TArray<FVector>& Positions = CPUSimulation.GetPositions();
    const TArray<FVector>& Velocities = CPUSimulation.GetVelocities();
    TArray<FTransform> Transforms;
    Transforms.SetNumUninitialized(Positions.Num());

    for(int32 Index = 0; Index < Positions.Num(); ++Index)
    {
        const FVector Direction = Velocities[Index].GetSafeNormal();
        const FQuat Rotation = Direction.IsNearlyZero()
            ? CPUMeshOrientation
            : FRotationMatrix::MakeFromX(Direction).ToQuat() * CPUMeshOrientation;

        Transforms[Index] = FTransform(Rotation, Positions[Index], CPUMeshScale);
    }

    CPUVisualizer->UpdateInstances(Transforms);
}

void UBoidManager::DestroyAllCPUBoids()
{
    CPUSimulation.Reset();
    CPUMeshScale = FVector::OneVector;
    CPUMeshOrientation = FQuat::Identity;

    if(CPUVisualizer)
    {
        CPUVisualizer->Destroy();
        CPUVisualizer = nullptr;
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

    const int32 TargetCount = FMath::Max(0, BoidsToSpawn);
    CPUSimulation.Resize(TargetCount, CachedWorldBounds, VMin);

    const FBoidVisualInfo VisualInfo = ResolveBoidVisualInfo(BoidClassToSpawn.Get());
    if(TargetCount == 0)
    {
        if(CPUVisualizer)
        {
            CPUVisualizer->InitializeInstances(
                VisualInfo.Mesh, VisualInfo.Material, 0, TArray<FTransform>());
        }
        return;
    }

    if(!VisualInfo.Mesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: no mesh available for the CPU boids."));
        return;
    }

    if(!CPUVisualizer)
    {
        CPUVisualizer = World->SpawnActor<ABoidsGPUVisualizer>();
        if(!CPUVisualizer)
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: failed to spawn the CPU visualizer."));
            return;
        }
    }

    CPUMeshScale = VisualInfo.MeshScale;
    CPUMeshOrientation = VisualInfo.MeshOrientation;

    TArray<FTransform> InitialTransforms;
    InitialTransforms.SetNumUninitialized(TargetCount);

    const TArray<FVector>& Positions = CPUSimulation.GetPositions();
    const TArray<FVector>& Velocities = CPUSimulation.GetVelocities();
    for(int32 Index = 0; Index < TargetCount; ++Index)
    {
        InitialTransforms[Index] = FTransform(
            Velocities[Index].Rotation().Quaternion() * CPUMeshOrientation,
            Positions[Index],
            CPUMeshScale);
    }

    CPUVisualizer->InitializeInstances(
        VisualInfo.Mesh, VisualInfo.Material, TargetCount, InitialTransforms);
}

bool UBoidManager::ApplySimulationConfig(EBoidsWorkMode InMode, int32 InBoidCount)
{
    if(!WorldBoundaries || InBoidCount <= 0)
    {
        return false;
    }

    const int32 WorkModeOverride = CVarBoidsWorkModeOverride.GetValueOnGameThread();
    WorkMode = WorkModeOverride >= 0
        ? static_cast<EBoidsWorkMode>(FMath::Clamp(WorkModeOverride, 0, static_cast<int32>(EBoidsWorkMode::GPUCompute)))
        : InMode;
    BoidsToSpawn = InBoidCount;
    bShowSpatialPartition = false;

    RefreshWorldBounds();
    if(!CachedWorldBounds.IsValid)
    {
        return false;
    }

    StopGPUComputeSimulation();
    DestroyAllCPUBoids();

    if(WorkMode == EBoidsWorkMode::GPUCompute)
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

    if(WorkMode == EBoidsWorkMode::GPUCompute)
    {
        return GPUComputeSim.IsValid() && GPUComputeStates.Num() == BoidsToSpawn;
    }

    return CPUSimulation.Num() == BoidsToSpawn && CPUVisualizer != nullptr;
}

void UBoidManager::ApplySettings(UBoidsSettings* Settings)
{
    if(!Settings)
    {
        return;
    }

    if(Settings->NeighbourDistanceCheck <= 0.f)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: NeighbourDistanceCheck must be positive; ignoring settings update."));
        return;
    }

    VMin = Settings->VMin;
    VMax = Settings->VMax;

    // Squared distance is cheaper than distance
    NeighbourDistanceCheck = Settings->NeighbourDistanceCheck;
    SqrNeighbourDistanceCheck = Settings->NeighbourDistanceCheck * Settings->NeighbourDistanceCheck;

    WorldBoundaries = Settings->WorldBoundaries.LoadSynchronous();
    if(!WorldBoundaries)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: WorldBoundaries could not be loaded; boid simulation disabled."));
        return;
    }

    WorldEdgeBuffer = Settings->WorldEdgeBuffer;
    SqrWorldEdgeBuffer = Settings->WorldEdgeBuffer * Settings->WorldEdgeBuffer;

    SeparationWeight = Settings->SeparationWeight;
    AlignmentWeight = Settings-> AlignmentWeight;
    CohesionWeight = Settings->CohesionWeight;

    BoidsToSpawn = Settings->BoidsToSpawn;
    BoidClassToSpawn = Settings->BoidClassToSpawn;

    RefreshWorldBounds();

    WorkMode = Settings->WorkMode;

    const int32 WorkModeOverride = CVarBoidsWorkModeOverride.GetValueOnGameThread();
    if(WorkModeOverride >= 0)
    {
        WorkMode = static_cast<EBoidsWorkMode>(
            FMath::Clamp(WorkModeOverride, 0, static_cast<int32>(EBoidsWorkMode::GPUCompute)));
    }

    bShowSpatialPartition = Settings->bShowSpatialPartition;

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: work mode %d (%s)"),
        static_cast<int32>(WorkMode), WorkModeOverride >= 0 ? TEXT("override") : TEXT("asset"));

    if(WorkMode == EBoidsWorkMode::GPUCompute)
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
