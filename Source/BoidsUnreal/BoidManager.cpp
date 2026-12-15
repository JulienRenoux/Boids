#include "BoidManager.h"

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
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Materials/MaterialInterface.h"
#include "Math/Color.h"
#include "Math/MathFwd.h"
#include "Math/Vector.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

DECLARE_STATS_GROUP(TEXT("BoidsStats"), STATGROUP_Boids, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("GPUTotal"), STAT_GPUTotal, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("GPUBoid"), STAT_GPUBoid, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("CPUBoids"), STAT_CPUBoids, STATGROUP_Boids);

DECLARE_STATS_GROUP(TEXT("BoidsDetail"), STATGROUP_BoidsDetail, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("BoidManagerTick"), STAT_BoidManagerTick, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridWork"), STAT_FlatGridWork, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelWork"), STAT_FlatGridParallelWork, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridBuild"), STAT_FlatGridBuild, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridSort"), STAT_FlatGridSort, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridForce"), STAT_FlatGridForce, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelForce"), STAT_FlatGridParallelForce, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridIntegrate"), STAT_FlatGridIntegrate, STATGROUP_BoidsDetail);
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
    StartBenchmarkIfRequested();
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
            TickBenchmark();
            return;
        }

        // A moved/rescaled volume or a spawn-count change invalidates both the
        // state buffers and the instance transforms. Rebuild from scratch.
        if(GPUComputeLastBoidCount != BoidsToSpawn || !GPUComputeLastBounds.Equals(CachedWorldBounds))
        {
            StopGPUComputeSimulation();
            StartGPUComputeSimulation();
            FinishCPUBoids();
            TickBenchmark();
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
        TickBenchmark();
        return;
    }

    switch(WorkMode)
    {
        case EBoidsWorkMode::Parallel:
            ParallelWork(DeltaTime);
            break;
        case EBoidsWorkMode::ParallelFlat:
            ParallelWorkFlat(DeltaTime);
            break;
        case EBoidsWorkMode::SpatialParition:
            SpatialParitionWork(DeltaTime);
            break;
        case EBoidsWorkMode::FlatGrid:
            FlatGridWork(DeltaTime);
            break;
        case EBoidsWorkMode::FlatGridParallel:
            FlatGridParallelWork(DeltaTime);
            break;
        case EBoidsWorkMode::Sequential:
        default:
            SequentialWork(DeltaTime);
            break;
    }

    {
        SCOPE_CYCLE_COUNTER(STAT_VisualizerUpdate);
        UpdateCPUVisualizer();
    }

    FinishCPUBoids();

    if(bShowSpatialPartition)
    {
        DrawGridDebug();
    }

    TickBenchmark();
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

namespace
{
    FVector ComputeRandomFallbackVelocity(const FVector& CurrentVelocity, float InVMin)
    {
        const FVector Forward = CurrentVelocity.IsNearlyZero()
            ? FVector::ForwardVector
            : CurrentVelocity.GetSafeNormal();
        return FMath::VRandCone(Forward, FMath::DegreesToRadians(180.f)) * InVMin;
    }
}

FVector UBoidManager::ApplyWorldBoundaries(const FVector& BoidLocation)
{
    FVector CourseCorrection = FVector::ZeroVector;

    const FVector& WorldCenter = CachedWorldCenter;
    const FBox& BoundingBox = CachedWorldBounds;
    bool bIsInside;
    FVector ClosestPointToBoid = GetClosestPointOnBoxSurface(BoundingBox, BoidLocation, bIsInside);

    FVector BoidDistanceToWorldEdge = BoidLocation - ClosestPointToBoid;
    float DistanceToWorldEdgeDistance = BoidDistanceToWorldEdge.SquaredLength();
    if(DistanceToWorldEdgeDistance < SqrWorldEdgeBuffer || !bIsInside)
    {
        FVector TowardWorldCenter = WorldCenter - BoidLocation;
        TowardWorldCenter.Normalize();
        if(bIsInside)
        {
            CourseCorrection = TowardWorldCenter * SqrWorldEdgeBuffer / DistanceToWorldEdgeDistance;
        }
        else 
        {
            CourseCorrection =  TowardWorldCenter * VMax;
        }
    }

    return CourseCorrection;
}

FVector UBoidManager::GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside)
{
    if (bIsInside = Box.IsInside(Point);
        !bIsInside)
    {
        return Box.GetClosestPointTo(Point);
    }

    const FVector& Min = Box.Min;
    const FVector& Max = Box.Max;

    // -X
    double BestDist = Point.X - Min.X;
    FVector BestPoint(Min.X, Point.Y, Point.Z);

    auto ConsiderFace = [&](double Dist, const FVector& Candidate)
    {
        if (Dist < BestDist)
        {
            BestDist = Dist;
            BestPoint = Candidate;
        }
    };

    ConsiderFace(Max.X - Point.X, FVector(Max.X, Point.Y, Point.Z)); // +X
    ConsiderFace(Point.Y - Min.Y, FVector(Point.X, Min.Y, Point.Z)); // -Y
    ConsiderFace(Max.Y - Point.Y, FVector(Point.X, Max.Y, Point.Z)); // +Y
    ConsiderFace(Point.Z - Min.Z, FVector(Point.X, Point.Y, Min.Z)); // -Z
    ConsiderFace(Max.Z - Point.Z, FVector(Point.X, Point.Y, Max.Z)); // +Z

    return BestPoint;
}

void UBoidManager::MoveBoid(int32 Index, const FVector& Velocity, float DeltaTime)
{
    if(!CPUPositions.IsValidIndex(Index) || !CPUVelocities.IsValidIndex(Index))
    {
        return;
    }

    CPUPositions[Index] += Velocity * DeltaTime;
    CPUVelocities[Index] = Velocity;
}

void UBoidManager::ParallelWork(float DeltaTime)
{
    const int32 Num = CPUPositions.Num();
    TArray<FVector> NewVelocities;
    NewVelocities.SetNumUninitialized(Num);
    ParallelFor(Num, [&](int32 Idx)
    {
        const FVector BoidLocation = CPUPositions[Idx];
        const FVector BoidVelocity = CPUVelocities[Idx];
        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;
        for(int32 NeighbourIndex = 0; NeighbourIndex < Num; ++NeighbourIndex)
        {
            if(NeighbourIndex == Idx)
            {
                continue;
            }

            // distance check
            const FVector NeighborLocation = CPUPositions[NeighbourIndex];
            const FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            const double VectorLenght = DistanceToNeighbor.SquaredLength();
            if(VectorLenght > SqrNeighbourDistanceCheck)
            {
                continue;
            }

            // store these in accumulators
            SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
            AlignmentVector += CPUVelocities[NeighbourIndex];
            CohesionVector += NeighborLocation;
            ++n;
        }

        // process accs once parallelFor is done, using another parallelFor : not sure -> small arrays
        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= BoidVelocity;
            CohesionVector /= n;
            CohesionVector -= BoidLocation;
        }

        FVector NewVelocity = BoidVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        // store in final result array
        NewVelocities[Idx] = NewVelocity;
    });

    for(int32 i = 0; i < NewVelocities.Num(); ++i)
    {
        MoveBoid(i, NewVelocities[i], DeltaTime);
    }
}

namespace
{
    // Accumulated flocking forces for a single boid.
    struct FBoidAccumulator
    {
        FVector Separation = FVector::ZeroVector;
        FVector Alignment = FVector::ZeroVector;
        FVector Cohesion = FVector::ZeroVector;
        int32 Count = 0;
    };

    // Task-local workspace: every parallel task owns its own per-boid
    // accumulators, so the flat pair loop needs no locks or atomics.
    struct FBoidPartialSums
    {
        TArray<FBoidAccumulator> Sums;

        explicit FBoidPartialSums(int32 Num)
        {
            Sums.SetNum(Num);
        }
    };
}

void UBoidManager::ParallelWorkFlat(float DeltaTime)
{
    const int32 Num = CPUPositions.Num();
    if(Num == 0)
    {
        return;
    }

    // Flatten the (boid, neighbour) nested loop into a single 1D index space
    TArray<FBoidPartialSums> Contexts;
    ParallelForWithTaskContext(TEXT("BoidsFlat"), Contexts, Num * Num,
        [Num](int32 /*ContextIndex*/, int32 /*NumContexts*/)
        {
            return FBoidPartialSums(Num);
        },
        [&](FBoidPartialSums& Ctx, int32 Idx)
        {
            const int32 i = Idx / Num;
            const int32 j = Idx % Num;

            // self check
            if(i == j)
            {
                return;
            }

            // distance check
            const FVector BoidLocation = CPUPositions[i];
            const FVector NeighborLocation = CPUPositions[j];
            const FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            const double VectorLength = DistanceToNeighbor.SquaredLength();
            if(VectorLength > SqrNeighbourDistanceCheck)
            {
                return;
            }

            // store this pair's contribution in the task-local accumulator
            FBoidAccumulator& Sum = Ctx.Sums[i];
            Sum.Separation += DistanceToNeighbor / (VectorLength * 0.0001f);
            Sum.Alignment += CPUVelocities[j];
            Sum.Cohesion += NeighborLocation;
            ++Sum.Count;
        });

    // Merge the task-local accumulators
    TArray<FBoidAccumulator> Sums;
    Sums.SetNum(Num);

    for(const FBoidPartialSums& Ctx : Contexts)
    {
        for(int32 i = 0; i < Num; ++i)
        {
            const FBoidAccumulator& Partial = Ctx.Sums[i];
            FBoidAccumulator& Sum = Sums[i];
            Sum.Separation += Partial.Separation;
            Sum.Alignment += Partial.Alignment;
            Sum.Cohesion += Partial.Cohesion;
            Sum.Count += Partial.Count;
        }
    }

    // Finish the per-boid computation. This cannot be done inside the flat loop
    // because the normalization, weights and boundary push are per boid, not per
    // pair.
    TArray<FVector> NewVelocities;
    NewVelocities.SetNumUninitialized(Num);

    ParallelFor(Num, [&](int32 i)
    {
        const FVector BoidLocation = CPUPositions[i];
        const FVector BoidVelocity = CPUVelocities[i];
        FVector SeparationVector = Sums[i].Separation;
        FVector AlignmentVector = Sums[i].Alignment;
        FVector CohesionVector = Sums[i].Cohesion;
        const int32 n = Sums[i].Count;

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= BoidVelocity;
            CohesionVector /= n;
            CohesionVector -= BoidLocation;
        }

        FVector NewVelocity = BoidVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocities[i] = NewVelocity.GetClampedToSize(VMin, VMax);
    });

    for(int32 i = 0; i < NewVelocities.Num(); ++i)
    {
        MoveBoid(i, NewVelocities[i], DeltaTime);
    }
}

void UBoidManager::SequentialWork(float DeltaTime)
{
    const int32 Num = CPUPositions.Num();
    for(int32 Index = 0; Index < Num; ++Index)
    {
        const FVector BoidLocation = CPUPositions[Index];
        const FVector BoidVelocity = CPUVelocities[Index];
        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;
        for(int32 NeighbourIndex = 0; NeighbourIndex < Num; ++NeighbourIndex)
        {
            // self check
            if(NeighbourIndex == Index)
            {
                continue;
            }

            // distance check
            const FVector NeighborLocation = CPUPositions[NeighbourIndex];
            const FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            const double VectorLenght = DistanceToNeighbor.SquaredLength();
            if(VectorLenght > SqrNeighbourDistanceCheck)
            {
                continue;
            }

            SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
            AlignmentVector += CPUVelocities[NeighbourIndex];
            CohesionVector += NeighborLocation;
            ++n;
        }

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= BoidVelocity;
            CohesionVector /= n;
            CohesionVector -= BoidLocation;
        }

        FVector NewVelocity = BoidVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(Index, NewVelocity, DeltaTime);
    }
}

// bad cache locally + memory churn
void UBoidManager::SpatialParitionWork(float DeltaTime)
{
    const FBox Bounds = CachedWorldBounds.IsValid
        ? CachedWorldBounds
        : WorldBoundaries->GetBrushComponent()->Bounds.GetBox();
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(NeighbourDistanceCheck));
    int32 GridSize = FMath::Max(1, FMath::CeilToInt32((2 * Bounds.GetExtent().GetMax()) / CellSize));

    const int32 Num = CPUPositions.Num();
    SpatialPartition.Empty(); // favor move for Empty + SetNum for less churn
    SpatialPartition.SetNum(GridSize * GridSize * GridSize);
    for(int32 BoidIndex = 0; BoidIndex < Num; ++BoidIndex)
    {
        const FVector& BoidLocation = CPUPositions[BoidIndex];
        const int32 Y = FMath::Clamp((FMath::FloorToInt32(BoidLocation.Y - Bounds.Min.Y) / CellSize), 0, GridSize - 1);
        const int32 X = FMath::Clamp((FMath::FloorToInt32(BoidLocation.X - Bounds.Min.X) / CellSize), 0, GridSize - 1);
        const int32 Z = FMath::Clamp((FMath::FloorToInt32(BoidLocation.Z - Bounds.Min.Z) / CellSize), 0, GridSize - 1);

        const int32 Idx = Y * GridSize * GridSize
                    + X * GridSize
                    + Z;
        
        SpatialPartition[Idx].Add(BoidIndex);
    }

    for(int32 Index = 0; Index < Num; ++Index)
    {
        const FVector BoidLocation = CPUPositions[Index];
        const FVector BoidVelocity = CPUVelocities[Index];
        const int32 Y = FMath::Clamp((FMath::FloorToInt32(BoidLocation.Y - Bounds.Min.Y) / CellSize), 0, GridSize - 1);
        const int32 X = FMath::Clamp((FMath::FloorToInt32(BoidLocation.X - Bounds.Min.X) / CellSize), 0, GridSize - 1);
        const int32 Z = FMath::Clamp((FMath::FloorToInt32(BoidLocation.Z - Bounds.Min.Z) / CellSize), 0, GridSize - 1);

        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;

        TArray<int32> Neighbours;
        
        for(int32 y = -1; y <= 1; ++y)
        {
            for(int32 x = -1; x <= 1; ++x)
            {
                for(int32 z = -1; z <= 1; ++z)
                {
                    if(Y == 0 && y == -1)
                    {
                        continue;
                    }
                    if(X == 0 && x == -1)
                    {
                        continue;
                    }
                    if(Z == 0 && z == -1)
                    {
                        continue;
                    }

                    if(Y == GridSize - 1 && y == 1)
                    {
                        continue;
                    }
                    if(X == GridSize - 1 && x == 1)
                    {
                        continue;
                    }
                    if(Z == GridSize - 1 && z == 1)
                    {
                        continue;
                    }

                    const int32 CellIndex = (Y + y) * GridSize * GridSize
                                + (X + x) * GridSize
                                + (Z + z);
                    Neighbours.Add(CellIndex);
                }
            }
        }

        for(const int32 CellIndex : Neighbours)
        {
            for(const int32 NeighbourIndex : SpatialPartition[CellIndex])
            {
                // self check
                if(NeighbourIndex == Index)
                {
                    continue;
                }
    
                // distance check
                const FVector NeighborLocation = CPUPositions[NeighbourIndex];
                const FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
                const double VectorLenght = DistanceToNeighbor.SquaredLength();
                if(VectorLenght > SqrNeighbourDistanceCheck)
                {
                    continue;
                }
    
                SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
                AlignmentVector += CPUVelocities[NeighbourIndex];
                CohesionVector += NeighborLocation;
                ++n;
            }
        }

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= BoidVelocity;
            CohesionVector /= n;
            CohesionVector -= BoidLocation;
        }

        FVector NewVelocity = BoidVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(Index, NewVelocity, DeltaTime);
    }
}

int32 UBoidManager::PrepareFlatGrid()
{
    if(!WorldBoundaries || CPUPositions.Num() == 0 ||
        !FMath::IsFinite(NeighbourDistanceCheck) || NeighbourDistanceCheck <= 0.f)
    {
        return 0;
    }

    const FBox Bounds = CachedWorldBounds.IsValid
        ? CachedWorldBounds
        : WorldBoundaries->GetBrushComponent()->Bounds.GetBox();
    if(!Bounds.IsValid)
    {
        return 0;
    }

    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(NeighbourDistanceCheck));
    FlatGrid.Configure(Bounds, CellSize);

    const int32 NumBoids = CPUPositions.Num();
    FlatGridPositions = CPUPositions;
    FlatGridVelocities = CPUVelocities;

    {
        SCOPE_CYCLE_COUNTER(STAT_FlatGridBuild);
        FlatGrid.Build(FlatGridPositions);
    }

    // Copy the per-boid state into cell order. The neighbour loop then walks
    // contiguous memory instead of gathering through Items and weak pointers.
    {
        SCOPE_CYCLE_COUNTER(STAT_FlatGridSort);
        FlatGridSortedStates.SetNumUninitialized(NumBoids);
        for(int32 Slot = 0; Slot < NumBoids; ++Slot)
        {
            const int32 Item = FlatGrid.Items[Slot];
            FBoidGridState& State = FlatGridSortedStates[Slot];
            State.Position = FlatGridPositions[Item];
            State.Velocity = FlatGridVelocities[Item];
            State.Index = Item;
        }
    }

    return NumBoids;
}

FVector UBoidManager::ComputeFlatGridVelocity(int32 Slot) const
{
    const FBoidGridState& Self = FlatGridSortedStates[Slot];
    if(Self.Index == INDEX_NONE)
    {
        return FVector::ZeroVector;
    }

    const FVector BoidLocation = Self.Position;
    FBoidAccumulator Accumulator;

    FlatGrid.ForEachSlotNear(BoidLocation, [&](int32 NeighbourSlot)
    {
        if(NeighbourSlot == Slot)
        {
            return;
        }

        const FBoidGridState& Neighbour = FlatGridSortedStates[NeighbourSlot];
        if(Neighbour.Index == INDEX_NONE)
        {
            return;
        }

        const FVector DistanceToNeighbor = BoidLocation - Neighbour.Position;
        const double VectorLength = DistanceToNeighbor.SquaredLength();
        if(VectorLength > SqrNeighbourDistanceCheck)
        {
            return;
        }

        Accumulator.Separation += DistanceToNeighbor / (VectorLength * 0.0001f);
        Accumulator.Alignment += Neighbour.Velocity;
        Accumulator.Cohesion += Neighbour.Position;
        ++Accumulator.Count;
    });

    FVector AlignmentVector = Accumulator.Alignment;
    FVector CohesionVector = Accumulator.Cohesion;
    if(Accumulator.Count > 0)
    {
        AlignmentVector /= Accumulator.Count;
        AlignmentVector -= Self.Velocity;
        CohesionVector /= Accumulator.Count;
        CohesionVector -= BoidLocation;
    }

    return Self.Velocity
        + SeparationWeight * Accumulator.Separation
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;
}

void UBoidManager::IntegrateFlatGrid(int32 NumBoids, float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_FlatGridIntegrate);

    for(int32 Slot = 0; Slot < NumBoids; ++Slot)
    {
        const FBoidGridState& State = FlatGridSortedStates[Slot];
        const int32 BoidIndex = State.Index;
        if(BoidIndex == INDEX_NONE)
        {
            continue;
        }

        FVector NewVelocity = FlatGridNewVelocities[Slot];

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(State.Velocity, VMin);
        }

        NewVelocity += ApplyWorldBoundaries(CPUPositions[BoidIndex]);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(BoidIndex, NewVelocity, DeltaTime);
    }
}

void UBoidManager::FlatGridWork(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_FlatGridWork);

    const int32 NumBoids = PrepareFlatGrid();
    if(NumBoids == 0)
    {
        return;
    }

    FlatGridNewVelocities.SetNumUninitialized(NumBoids);
    {
        SCOPE_CYCLE_COUNTER(STAT_FlatGridForce);
        for(int32 Slot = 0; Slot < NumBoids; ++Slot)
        {
            FlatGridNewVelocities[Slot] = ComputeFlatGridVelocity(Slot);
        }
    }

    IntegrateFlatGrid(NumBoids, DeltaTime);
}

void UBoidManager::FlatGridParallelWork(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_FlatGridParallelWork);

    const int32 NumBoids = PrepareFlatGrid();
    if(NumBoids == 0)
    {
        return;
    }

    FlatGridNewVelocities.SetNumUninitialized(NumBoids);
    {
        SCOPE_CYCLE_COUNTER(STAT_FlatGridParallelForce);
        ParallelFor(NumBoids, [&](int32 Slot)
        {
            FlatGridNewVelocities[Slot] = ComputeFlatGridVelocity(Slot);
        });
    }

    IntegrateFlatGrid(NumBoids, DeltaTime);
}

void UBoidManager::DrawGridDebug()
{
    if(!WorldBoundaries)
    {
        return;
    }

    if(WorkMode == EBoidsWorkMode::FlatGrid || WorkMode == EBoidsWorkMode::FlatGridParallel)
    {
        const float HalfCell = FlatGrid.GetCellSize() * 0.5f;
        for(int32 i = 0; i < FlatGrid.CellCount; ++i)
        {
            int32 Begin = 0;
            int32 End = 0;
            FlatGrid.CellRange(i, Begin, End);
            const FColor Color = Begin == End ? FColor::Red : FColor::Green;
            DrawDebugBox(GetWorld(), FlatGrid.GetCellCenter(i), FVector(HalfCell),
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
    if(SpatialPartition.Num() != GridSize * GridSize * GridSize)
    {
        return;
    }

    for(int32 i = 0; i < SpatialPartition.Num(); ++i)
    {
        const int32 Y = i / (GridSize * GridSize);
        const int32 X = (i / GridSize) % GridSize;
        const int32 Z = i % GridSize;
        FVector Center = FVector(X + 0.5, Y + 0.5, Z + 0.5) * CellSize;
        Center += Bounds.Min;
        const FColor Color = SpatialPartition[i].IsEmpty() ? FColor::Red : FColor::Green;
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
    if(!CPUVisualizer || CPUPositions.Num() == 0)
    {
        return;
    }

    TArray<FTransform> Transforms;
    Transforms.SetNumUninitialized(CPUPositions.Num());

    for(int32 Index = 0; Index < CPUPositions.Num(); ++Index)
    {
        const FVector Direction = CPUVelocities[Index].GetSafeNormal();
        const FQuat Rotation = Direction.IsNearlyZero()
            ? CPUMeshOrientation
            : FRotationMatrix::MakeFromX(Direction).ToQuat() * CPUMeshOrientation;

        Transforms[Index] = FTransform(Rotation, CPUPositions[Index], CPUMeshScale);
    }

    CPUVisualizer->UpdateInstances(Transforms);
}

void UBoidManager::DestroyAllCPUBoids()
{
    CPUPositions.Reset();
    CPUVelocities.Reset();
    SpatialPartition.Reset();
    FlatGridPositions.Reset();
    FlatGridVelocities.Reset();
    FlatGridSortedStates.Reset();
    FlatGridNewVelocities.Reset();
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
    const int32 PreviousCount = CPUPositions.Num();
    CPUPositions.SetNum(TargetCount);
    CPUVelocities.SetNum(TargetCount);

    for(int32 Index = PreviousCount; Index < TargetCount; ++Index)
    {
        CPUPositions[Index] = FMath::RandPointInBox(CachedWorldBounds);
        CPUVelocities[Index] = FMath::VRand() * VMin;
    }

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

    for(int32 Index = 0; Index < TargetCount; ++Index)
    {
        InitialTransforms[Index] = FTransform(
            CPUVelocities[Index].Rotation().Quaternion() * CPUMeshOrientation,
            CPUPositions[Index],
            CPUMeshScale);
    }

    CPUVisualizer->InitializeInstances(
        VisualInfo.Mesh, VisualInfo.Material, TargetCount, InitialTransforms);
}

void UBoidManager::StartBenchmarkIfRequested()
{
    if(!FParse::Param(FCommandLine::Get(), TEXT("BoidsBenchmark")))
    {
        return;
    }

    if(!CachedSettings)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: benchmark requested but DA_BoidsSettings is not loaded."));
        return;
    }

    BenchmarkOutputPath = FPaths::Combine(FPaths::ProjectDir(), TEXT("PERF_DATA.csv"));
    FParse::Value(FCommandLine::Get(), TEXT("BoidsBenchmarkOutput="), BenchmarkOutputPath);
    BenchmarkOutputPath = FPaths::ConvertRelativePathToFull(BenchmarkOutputPath);
    const FString OutputDirectory = FPaths::GetPath(BenchmarkOutputPath);
    if(!OutputDirectory.IsEmpty())
    {
        IFileManager::Get().MakeDirectory(*OutputDirectory, true);
    }

    if(IConsoleVariable* MaxFPS = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
    {
        MaxFPS->Set(0, ECVF_SetByConsole);
    }
    if(IConsoleVariable* VSync = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync")))
    {
        VSync->Set(0, ECVF_SetByConsole);
    }

    const int32 AllCounts[] = {500, 1000, 2000, 5000, 10000};
    const int32 MidCounts[] = {15000, 20000};
    const int32 FastCounts[] = {15000, 20000, 30000, 40000, 50000};
    const TCHAR* ModeNames[] = {
        TEXT("Sequential"),
        TEXT("Parallel"),
        TEXT("ParallelFlat"),
        TEXT("SpatialParition"),
        TEXT("FlatGrid"),
        TEXT("FlatGridParallel"),
        TEXT("GPUCompute")
    };

    BenchmarkCases.Reset();
    const int32 NumModes = static_cast<int32>(sizeof(ModeNames) / sizeof(ModeNames[0]));
    for(int32 ModeIndex = 0; ModeIndex < NumModes; ++ModeIndex)
    {
        for(int32 Count : AllCounts)
        {
            FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
            Case.ModeIndex = ModeIndex;
            Case.BoidCount = Count;
            Case.ModeName = ModeNames[ModeIndex];
        }
        if(ModeIndex >= static_cast<int32>(EBoidsWorkMode::SpatialParition))
        {
            for(int32 Count : FastCounts)
            {
                FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
                Case.ModeIndex = ModeIndex;
                Case.BoidCount = Count;
                Case.ModeName = ModeNames[ModeIndex];
            }
        }
        else if(ModeIndex == static_cast<int32>(EBoidsWorkMode::Parallel)
            || ModeIndex == static_cast<int32>(EBoidsWorkMode::ParallelFlat))
        {
            for(int32 Count : MidCounts)
            {
                FBenchmarkCase& Case = BenchmarkCases.AddDefaulted_GetRef();
                Case.ModeIndex = ModeIndex;
                Case.BoidCount = Count;
                Case.ModeName = ModeNames[ModeIndex];
            }
        }
    }

    BenchmarkCsvRows.Reset();
    BenchmarkCsvRows.Add(TEXT("ModeIndex,Mode,Boids,CPUBoidsMs,GPUBoidMs,GPUTotalMs,FrameMs,FPS,Frames"));
    BenchmarkCaseIndex = -1;
    bBenchmarkActive = true;
    bBenchmarkComplete = false;
    bBenchmarkMeasuring = false;

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark starting with %d cases, output '%s'."),
        BenchmarkCases.Num(), *BenchmarkOutputPath);
    BeginNextBenchmarkCase();
}

void UBoidManager::BeginNextBenchmarkCase()
{
    if(!bBenchmarkActive)
    {
        return;
    }

    ++BenchmarkCaseIndex;
    if(!BenchmarkCases.IsValidIndex(BenchmarkCaseIndex))
    {
        bBenchmarkActive = false;
        bBenchmarkComplete = true;

        FString Output;
        for(const FString& Row : BenchmarkCsvRows)
        {
            Output += Row;
            Output += TEXT("\n");
        }
        const bool bSaved = FFileHelper::SaveStringToFile(
            Output, *BenchmarkOutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        if(bSaved)
        {
            UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark complete, wrote %d rows to '%s'."),
                BenchmarkCsvRows.Num() - 1, *BenchmarkOutputPath);
        }
        else
        {
            UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: benchmark failed to write '%s'."), *BenchmarkOutputPath);
        }
        return;
    }

    const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
    ApplySimulationConfig(static_cast<EBoidsWorkMode>(Case.ModeIndex), Case.BoidCount);

    bBenchmarkMeasuring = false;
    BenchmarkWarmupFrames = 0;
    BenchmarkSampleFrames = 0;
    BenchmarkCaseStartTime = FPlatformTime::Seconds();
    BenchmarkLastFrameTime = BenchmarkCaseStartTime;
    BenchmarkSumCPUBoidsMs = 0.0;
    BenchmarkSumGPUBoidMs = 0.0;
    BenchmarkSumGPUTotalMs = 0.0;
    BenchmarkSumFrameMs = 0.0;

    UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark case %d/%d mode %d (%s), boids %d."),
        BenchmarkCaseIndex + 1, BenchmarkCases.Num(), Case.ModeIndex, *Case.ModeName, Case.BoidCount);
}

void UBoidManager::TickBenchmark()
{
    if(bBenchmarkComplete)
    {
        bBenchmarkComplete = false;
        UE_LOG(LogTemp, Display, TEXT("BoidsSettings: benchmark exiting."));
        FPlatformMisc::RequestExit(false);
        return;
    }

    if(!bBenchmarkActive || !BenchmarkCases.IsValidIndex(BenchmarkCaseIndex))
    {
        return;
    }

    const double Now = FPlatformTime::Seconds();
    const double FrameMs = BenchmarkLastFrameTime > 0.0
        ? (Now - BenchmarkLastFrameTime) * 1000.0
        : 0.0;
    BenchmarkLastFrameTime = Now;

    if(!bBenchmarkMeasuring)
    {
        ++BenchmarkWarmupFrames;
        if(BenchmarkWarmupFrames < 5 || (Now - BenchmarkCaseStartTime) < 0.15)
        {
            return;
        }

        bBenchmarkMeasuring = true;
        BenchmarkSampleFrames = 0;
        BenchmarkSampleStartTime = Now;
        BenchmarkSumCPUBoidsMs = 0.0;
        BenchmarkSumGPUBoidMs = 0.0;
        BenchmarkSumGPUTotalMs = 0.0;
        BenchmarkSumFrameMs = 0.0;
        return;
    }

    ++BenchmarkSampleFrames;
    BenchmarkSumCPUBoidsMs += GetLastFrameStats().CPUBoidsMs;
    BenchmarkSumGPUBoidMs += GetLastFrameStats().GPUBoidMs;
    BenchmarkSumGPUTotalMs += GetLastFrameStats().GPUTotalMs;
    BenchmarkSumFrameMs += FrameMs;

    const double Elapsed = Now - BenchmarkSampleStartTime;
    if((BenchmarkSampleFrames >= 60 && Elapsed >= 3.0) || Elapsed >= 7.5)
    {
        const FBenchmarkCase& Case = BenchmarkCases[BenchmarkCaseIndex];
        const double InvSamples = 1.0 / static_cast<double>(FMath::Max(1, BenchmarkSampleFrames));
        const double AvgCPUBoidsMs = BenchmarkSumCPUBoidsMs * InvSamples;
        const double AvgGPUBoidMs = BenchmarkSumGPUBoidMs * InvSamples;
        const double AvgGPUTotalMs = BenchmarkSumGPUTotalMs * InvSamples;
        const double AvgFrameMs = BenchmarkSumFrameMs * InvSamples;
        const double FPS = AvgFrameMs > 0.0 ? 1000.0 / AvgFrameMs : 0.0;

        const FString Row = FString::Printf(
            TEXT("%d,%s,%d,%.4f,%.4f,%.4f,%.4f,%.2f,%d"),
            Case.ModeIndex, *Case.ModeName, Case.BoidCount,
            AvgCPUBoidsMs, AvgGPUBoidMs, AvgGPUTotalMs, AvgFrameMs, FPS, BenchmarkSampleFrames);
        BenchmarkCsvRows.Add(Row);
        UE_LOG(LogTemp, Display, TEXT("BOIDS_PERF,%s"), *Row);

        BeginNextBenchmarkCase();
    }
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

    return CPUPositions.Num() == BoidsToSpawn && CPUVisualizer != nullptr;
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
