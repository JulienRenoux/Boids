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
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Math/Color.h"
#include "Math/MathFwd.h"
#include "Math/Vector.h"
#include "NiagaraComponent.h"
#include "NiagaraEmitterInstance.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemInstance.h"
#include "NiagaraSystemInstanceController.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

DECLARE_STATS_GROUP(TEXT("BoidsStats"), STATGROUP_Boids, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("BoidManagerTick"), STAT_BoidManagerTick, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridWork"), STAT_FlatGridWork, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelWork"), STAT_FlatGridParallelWork, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridBuild"), STAT_FlatGridBuild, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridSort"), STAT_FlatGridSort, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridForce"), STAT_FlatGridForce, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelForce"), STAT_FlatGridParallelForce, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("FlatGridIntegrate"), STAT_FlatGridIntegrate, STATGROUP_Boids);
DECLARE_CYCLE_STAT(TEXT("GPUComputeUpdate"), STAT_GPUComputeUpdate, STATGROUP_Boids);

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
    StopGPUSimulation();
    StopGPUComputeSimulation();
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_BoidManagerTick);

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

    if(WorkMode == EBoidsWorkMode::GPU)
    {
        if(GPUBoidComponent)
        {
            // Spawned during OnWorldBeginPlay, which can run before the world reports
            // HasBegunPlay(); Activate() is deferred in that case. Retry once the
            // world is actually running instead of waiting forever.
            if(GetWorld() && GetWorld()->HasBegunPlay() && !GPUBoidComponent->IsActive())
            {
                GPUBoidComponent->Activate();
            }

            if(GPUSpawnStopTime > 0.f && GetWorld())
            {
                const float Now = GetWorld()->GetTimeSeconds();
                int32 SpawnedParticles = 0;
                if (FNiagaraSystemInstanceControllerPtr Controller = GPUBoidComponent->GetSystemInstanceController())
                {
                    if (FNiagaraSystemInstance* Instance = Controller->GetSystemInstance_Unsafe())
                    {
                        for (const FNiagaraEmitterInstanceRef& EmitterInstance : Instance->GetEmitters())
                        {
                            SpawnedParticles += EmitterInstance->GetNumParticles();
                        }
                    }
                }
                const bool bReachedTarget = SpawnedParticles >= BoidsToSpawn;
                const bool bKeepSpawning = Now < GPUSpawnStopTime && !bReachedTarget;
                GPUBoidComponent->SetVariableFloat(TEXT("User.SpawnRate"),
                    bKeepSpawning ? static_cast<float>(BoidsToSpawn) : 0.f);
                if(!bKeepSpawning)
                {
                    GPUSpawnStopTime = 0.f;
                }
            }

            // A moved/rescaled volume changes the fixed bounds and the valid spawn
            // volume. Rebuild once; weight changes are pushed without a reset.
            if(!GPULastBounds.Equals(CachedWorldBounds))
            {
                const FVector Origin = CachedWorldBounds.GetCenter();
                GPUBoidComponent->SetWorldLocation(Origin);
                GPUBoidComponent->SetSystemFixedBounds(
                    FBox(CachedWorldBounds.Min - Origin, CachedWorldBounds.Max - Origin));
                GPUSpawnStopTime = GetWorld() ? GetWorld()->GetTimeSeconds() + 2.5f : 0.f;
                PushGPUSettings();
                GPUBoidComponent->ResetSystem();
                GPULastBounds = CachedWorldBounds;
                GPULastBoidCount = BoidsToSpawn;
                bGPUParamsDirty = false;
            }
            else if(bGPUParamsDirty)
            {
                PushGPUSettings();
                bGPUParamsDirty = false;
            }
        }
        return;
    }

    if(WorkMode == EBoidsWorkMode::GPUCompute)
    {
        if(!GPUComputeSim.IsValid())
        {
            StartGPUComputeSimulation();
        }

        if(!GPUComputeSim.IsValid())
        {
            return;
        }

        // A moved/rescaled volume or a spawn-count change invalidates both the
        // state buffers and the instance transforms. Rebuild from scratch.
        if(GPUComputeLastBoidCount != BoidsToSpawn || !GPUComputeLastBounds.Equals(CachedWorldBounds))
        {
            StopGPUComputeSimulation();
            StartGPUComputeSimulation();
            return;
        }

        {
            SCOPE_CYCLE_COUNTER(STAT_GPUComputeUpdate);
            GPUComputeSim->EnqueueFrame(BuildGPUComputeParams(DeltaTime));
        }

        if(GPUComputeSim->ConsumeReadback(GPUComputeStates))
        {
            UpdateGPUComputeVisualizer();
        }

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

FVector UBoidManager::ApplyWorldBoundaries(ABoid* InBoid)
{
    FVector CourseCorrection = FVector::ZeroVector;

    FVector BoidLocation = InBoid->GetActorLocation();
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

void UBoidManager::MoveBoid(ABoid* Boid, const FVector& Velocity, float DeltaTime)
{
    Boid->SetActorLocationAndRotation(
        Boid->GetActorLocation() + Velocity * DeltaTime,
        Velocity.Rotation(),
        false);
    Boid->CustomVelocity = Velocity;
}

void UBoidManager::ParallelWork(float DeltaTime)
{
    TArray<FVector> NewVelocities;
    NewVelocities.SetNumUninitialized(Boids.Num());
    ParallelFor(Boids.Num(), [&](int32 Idx)
    {
        // flatten 2D loop using i = idx / Boids.Num() and y  = idx % Boids.Num()
        TWeakObjectPtr<ABoid> WeakBoid = Boids[Idx];

        ABoid* Boid = WeakBoid.Get();
        if(!Boid)
        {
            NewVelocities[Idx] = FVector::ZeroVector;
            return;
        }

        FVector BoidLocation = Boid->GetActorLocation();
        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;
        for(TWeakObjectPtr<ABoid> WeakNeighbour : Boids)
        {
            // self check
            ABoid* Neighbour = WeakNeighbour.Get();
            if(!Neighbour || Boid == Neighbour)
            {
                continue;
            }

            // distance check
            FVector NeighborLocation = Neighbour->GetActorLocation();
            FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            double VectorLenght = DistanceToNeighbor.SquaredLength();
            if(VectorLenght > SqrNeighbourDistanceCheck)
            {
                continue;
            }

            // store these in accumulators
            SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
            AlignmentVector += Neighbour->CustomVelocity;
            CohesionVector += Neighbour->GetActorLocation();
            ++n;
        }

        // process accs once parallelFor is done, using another parallelFor : not sure -> small arrays
        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= Boid->CustomVelocity;
            CohesionVector /= n;
            CohesionVector -= Boid->GetActorLocation();
        }

        FVector NewVelocity = Boid->CustomVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        NewVelocity += ApplyWorldBoundaries(Boid);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        // store in final result array
        NewVelocities[Idx] = NewVelocity;
    });

    // can't use parallelFor -> GameThread functions
    for(int i = 0; i < NewVelocities.Num(); ++i)
    {
        if(ABoid* Boid = Boids[i].Get();
        Boid)
        {
            MoveBoid(Boid, NewVelocities[i], DeltaTime);
        }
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
    const int32 Num = Boids.Num();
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

            ABoid* Boid = Boids[i].Get();
            ABoid* Neighbour = Boids[j].Get();
            // self check
            if(!Boid || !Neighbour || Boid == Neighbour)
            {
                return;
            }

            // distance check
            FVector BoidLocation = Boid->GetActorLocation();
            FVector NeighborLocation = Neighbour->GetActorLocation();
            FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            double VectorLength = DistanceToNeighbor.SquaredLength();
            if(VectorLength > SqrNeighbourDistanceCheck)
            {
                return;
            }

            // store this pair's contribution in the task-local accumulator
            FBoidAccumulator& Sum = Ctx.Sums[i];
            Sum.Separation += DistanceToNeighbor / (VectorLength * 0.0001f);
            Sum.Alignment += Neighbour->CustomVelocity;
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
        ABoid* Boid = Boids[i].Get();
        if(!Boid)
        {
            NewVelocities[i] = FVector::ZeroVector;
            return;
        }

        FVector SeparationVector = Sums[i].Separation;
        FVector AlignmentVector = Sums[i].Alignment;
        FVector CohesionVector = Sums[i].Cohesion;
        const int32 n = Sums[i].Count;

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= Boid->CustomVelocity;
            CohesionVector /= n;
            CohesionVector -= Boid->GetActorLocation();
        }

        FVector NewVelocity = Boid->CustomVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        NewVelocity += ApplyWorldBoundaries(Boid);
        NewVelocities[i] = NewVelocity.GetClampedToSize(VMin, VMax);
    });

    // can't use parallelFor -> GameThread functions
    for(int32 i = 0; i < NewVelocities.Num(); ++i)
    {
        if(ABoid* Boid = Boids[i].Get();
        Boid)
        {
            MoveBoid(Boid, NewVelocities[i], DeltaTime);
        }
    }
}

void UBoidManager::SequentialWork(float DeltaTime)
{
    for(TWeakObjectPtr<ABoid> WeakBoid : Boids)
    {
        ABoid* Boid = WeakBoid.Get();
        if(!Boid)
        {
            return;
        }

        FVector BoidLocation = Boid->GetActorLocation();
        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;
        for(TWeakObjectPtr<ABoid> WeakNeighbour : Boids)
        {
            // self check
            ABoid* Neighbour = WeakNeighbour.Get();
            if(!Neighbour || Boid == Neighbour)
            {
                continue;
            }

            // distance check
            FVector NeighborLocation = Neighbour->GetActorLocation();
            FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
            double VectorLenght = DistanceToNeighbor.SquaredLength();
            if(VectorLenght > SqrNeighbourDistanceCheck)
            {
                continue;
            }

            SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
            AlignmentVector += Neighbour->CustomVelocity;
            CohesionVector += Neighbour->GetActorLocation();
            ++n;
        }

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= Boid->CustomVelocity;
            CohesionVector /= n;
            CohesionVector -= Boid->GetActorLocation();
        }

        FVector NewVelocity = Boid->CustomVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        NewVelocity += ApplyWorldBoundaries(Boid);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(Boid, NewVelocity, DeltaTime);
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

    SpatialPartition.Empty(); // favor move for Empty + SetNum for less churn
    SpatialPartition.SetNum(GridSize * GridSize * GridSize);
    for(TWeakObjectPtr<ABoid> Boid : Boids)
    {
        ABoid* BoidPtr = Boid.Get();
        if(!BoidPtr)
        {
            continue;
        }

        int32 Y = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Y - Bounds.Min.Y) / CellSize), 0, GridSize - 1);
        int32 X = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().X - Bounds.Min.X) / CellSize), 0, GridSize - 1);
        int32 Z = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Z - Bounds.Min.Z) / CellSize), 0, GridSize - 1);

        int32 Idx = Y * GridSize * GridSize
                    + X * GridSize
                    + Z;
        
        SpatialPartition[Idx].Add(Boid);
    }

    for(TWeakObjectPtr<ABoid> WeakBoid : Boids)
    {
        ABoid* Boid = WeakBoid.Get();
        if(!Boid)
        {
            return;
        }

        int32 Y = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Y - Bounds.Min.Y) / CellSize), 0, GridSize - 1);
        int32 X = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().X - Bounds.Min.X) / CellSize), 0, GridSize - 1);
        int32 Z = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Z - Bounds.Min.Z) / CellSize), 0, GridSize - 1);

        int32 Idx = Y * GridSize * GridSize
                    + X * GridSize
                    + Z;

        FVector BoidLocation = Boid->GetActorLocation();
        FVector SeparationVector = FVector::ZeroVector;
        FVector AlignmentVector = FVector::ZeroVector;
        FVector CohesionVector = FVector::ZeroVector;
        int32 n = 0;

        TArray<int32>Neighbours;
        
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

                    int32 i = (Y + y) * GridSize * GridSize
                                + (X + x) * GridSize
                                + (Z + z);
                    Neighbours.Add(i);
                }
            }
        }

        for(const int i : Neighbours)
        {
            for(TWeakObjectPtr<ABoid> WeakNeighbour : SpatialPartition[i])
            {
                // self check
                ABoid* Neighbour = WeakNeighbour.Get();
                if(!Neighbour || Boid == Neighbour)
                {
                    continue;
                }
    
                // distance check
                FVector NeighborLocation = Neighbour->GetActorLocation();
                FVector DistanceToNeighbor = BoidLocation - NeighborLocation;
                double VectorLenght = DistanceToNeighbor.SquaredLength();
                if(VectorLenght > SqrNeighbourDistanceCheck)
                {
                    continue;
                }
    
                SeparationVector += DistanceToNeighbor / (VectorLenght * 0.0001f);
                AlignmentVector += Neighbour->CustomVelocity;
                CohesionVector += Neighbour->GetActorLocation();
                ++n;
            }
        }

        if(n > 0)
        {
            AlignmentVector /= n;
            AlignmentVector -= Boid->CustomVelocity;
            CohesionVector /= n;
            CohesionVector -= Boid->GetActorLocation();
        }

        FVector NewVelocity = Boid->CustomVelocity
        + SeparationWeight * SeparationVector
        + AlignmentWeight * AlignmentVector
        + CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        NewVelocity += ApplyWorldBoundaries(Boid);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(Boid, NewVelocity, DeltaTime);
    }
}

int32 UBoidManager::PrepareFlatGrid()
{
    if(!WorldBoundaries || Boids.Num() == 0 ||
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

    // One actor access per boid. Dead weak pointers get a valid in-bounds position
    // and are skipped again when the neighbourhood is queried.
    const int32 NumBoids = Boids.Num();
    FlatGridPositions.SetNumUninitialized(NumBoids);
    FlatGridVelocities.SetNumUninitialized(NumBoids);
    FlatGridActors.SetNumUninitialized(NumBoids);
    for(int32 i = 0; i < NumBoids; ++i)
    {
        ABoid* Boid = Boids[i].Get();
        if(Boid)
        {
            FlatGridPositions[i] = Boid->GetActorLocation();
            FlatGridVelocities[i] = Boid->CustomVelocity;
            FlatGridActors[i] = Boid;
        }
        else
        {
            FlatGridPositions[i] = Bounds.Min;
            FlatGridVelocities[i] = FVector::ZeroVector;
            FlatGridActors[i] = nullptr;
        }
    }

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
            State.Actor = FlatGridActors[Item];
        }
    }

    return NumBoids;
}

FVector UBoidManager::ComputeFlatGridVelocity(int32 Slot) const
{
    const FBoidGridState& Self = FlatGridSortedStates[Slot];
    if(!Self.Actor)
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
        if(!Neighbour.Actor)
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
        ABoid* Boid = FlatGridSortedStates[Slot].Actor;
        if(!Boid)
        {
            continue;
        }

        FVector NewVelocity = FlatGridNewVelocities[Slot];

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            FVector RandomDirection = FMath::VRandCone(Boid->GetActorForwardVector(), FMath::DegreesToRadians(180));
            NewVelocity = RandomDirection * VMin;
        }

        NewVelocity += ApplyWorldBoundaries(Boid);
        NewVelocity = NewVelocity.GetClampedToSize(VMin, VMax);

        MoveBoid(Boid, NewVelocity, DeltaTime);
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

void UBoidManager::StartGPUSimulation()
{
    if(GPUBoidComponent)
    {
        bGPUParamsDirty = true;
        return;
    }

    if(!GPUBoidSystem)
    {
        GPUBoidSystem = GPUBoidSystemAsset.LoadSynchronous();
    }
    if(!GPUBoidSystem)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: GPUBoidSystem could not be loaded; GPU simulation disabled."));
        return;
    }

    if(!WorldBoundaries)
    {
        return;
    }

    RefreshWorldBounds();
    if(!CachedWorldBounds.IsValid)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: world bounds are invalid; GPU simulation disabled."));
        return;
    }

    UWorld* World = GetWorld();
    if(!World)
    {
        return;
    }

    // Spawn at the box center and give Niagara local-space bounds. The simulation
    // itself is world-space, so the user parameters stay in world coordinates.
    const FVector Origin = CachedWorldBounds.GetCenter();
    GPUBoidComponent = UNiagaraFunctionLibrary::SpawnSystemAtLocation(
        World,
        GPUBoidSystem,
        Origin,
        FRotator::ZeroRotator,
        FVector::OneVector,
        /*bAutoDestroy=*/false,
        /*bAutoActivate=*/false,
        ENCPoolMethod::None,
        /*bPreCullCheck=*/false);

    if(!GPUBoidComponent)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: failed to spawn the GPU boid system."));
        return;
    }

    // The world-boundary volume is a debug visualization and can occlude the
    // GPU particles when the camera is outside the box. Hide it while the GPU
    // simulation owns the visuals.
    WorldBoundaries->SetActorHiddenInGame(true);

    GPUBoidComponent->SetSystemFixedBounds(
        FBox(CachedWorldBounds.Min - Origin, CachedWorldBounds.Max - Origin));
    GPUSpawnStopTime = World->GetTimeSeconds() + 2.5f;
    PushGPUSettings();
    GPUBoidComponent->Activate();

    GPULastBoidCount = BoidsToSpawn;
    GPULastBounds = CachedWorldBounds;
    bGPUParamsDirty = false;
}

void UBoidManager::StopGPUSimulation()
{
    if(GPUBoidComponent)
    {
        GPUBoidComponent->Deactivate();
        GPUBoidComponent->DestroyComponent();
        GPUBoidComponent = nullptr;
    }

    if(WorldBoundaries)
    {
        WorldBoundaries->SetActorHiddenInGame(false);
    }

    GPULastBoidCount = INDEX_NONE;
    GPULastBounds = FBox(ForceInit);
    bGPUParamsDirty = false;
    GPUSpawnStopTime = 0.f;
}

void UBoidManager::PushGPUSettings()
{
    if(!GPUBoidComponent || !CachedWorldBounds.IsValid)
    {
        return;
    }

    GPUBoidComponent->SetVariableInt(TEXT("User.BoidCount"), BoidsToSpawn);
    GPUBoidComponent->SetVariableFloat(TEXT("User.VMin"), VMin);
    GPUBoidComponent->SetVariableFloat(TEXT("User.VMax"), VMax);
    GPUBoidComponent->SetVariableFloat(TEXT("User.NeighbourRadius"), NeighbourDistanceCheck);
    GPUBoidComponent->SetVariableFloat(TEXT("User.SeparationWeight"), SeparationWeight);
    GPUBoidComponent->SetVariableFloat(TEXT("User.AlignmentWeight"), AlignmentWeight);
    GPUBoidComponent->SetVariableFloat(TEXT("User.CohesionWeight"), CohesionWeight);
    GPUBoidComponent->SetVariableVec3(TEXT("User.BoxMin"), CachedWorldBounds.Min);
    GPUBoidComponent->SetVariableVec3(TEXT("User.BoxMax"), CachedWorldBounds.Max);
    GPUBoidComponent->SetVariableVec3(TEXT("User.BoxCenter"), CachedWorldBounds.GetCenter());
    GPUBoidComponent->SetVariableVec3(TEXT("User.BoxSize"), CachedWorldBounds.GetSize());
    GPUBoidComponent->SetVariableFloat(TEXT("User.EdgeBuffer"), WorldEdgeBuffer);

    const bool bSpawning = GPUSpawnStopTime > 0.f && GetWorld() && GetWorld()->GetTimeSeconds() < GPUSpawnStopTime;
    GPUBoidComponent->SetVariableFloat(TEXT("User.SpawnRate"), bSpawning ? static_cast<float>(BoidsToSpawn) : 0.f);

    const FVector WorldExtent = CachedWorldBounds.GetSize();
    const int32 GridResolution = FMath::Max(1, FMath::FloorToInt(WorldExtent.GetMax() / FMath::Max(NeighbourDistanceCheck, 1.f)));
    GPUBoidComponent->SetVariableInt(TEXT("User.GridResolution"), GridResolution);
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

    // Same visual as the Niagara path: BP_Boid's mesh/material/scale when
    // available, otherwise the engine cone.
    UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));
    UMaterialInterface* Material = nullptr;
    FVector MeshScale = FVector::OneVector;
    bool bFoundBoidVisual = false;

    // Prefer an explicitly configured boid class, but the native ABoid class
    // has no mesh of its own: fall through to BP_Boid in that case.
    if(UClass* BoidClass = BoidClassToSpawn.Get(); BoidClass && BoidClass != ABoid::StaticClass())
    {
        if(const ABoid* BoidCDO = Cast<ABoid>(BoidClass->GetDefaultObject()))
        {
            if(const UStaticMeshComponent* VisualComponent = FindBoidVisualComponent(BoidCDO))
            {
                Mesh = VisualComponent->GetStaticMesh();
                MeshScale = VisualComponent->GetRelativeScale3D();
                Material = VisualComponent->GetMaterial(0);
                bFoundBoidVisual = true;
            }
        }
    }

    // The Niagara builder hardcodes BP_Boid; do the same so the compute row
    // renders with the project's boid mesh even when the settings class is ABoid.
    if(!bFoundBoidVisual)
    {
        if(UClass* BoidBlueprintClass = LoadClass<AActor>(nullptr, TEXT("/Game/BP_Boid.BP_Boid_C")))
        {
            if(const ABoid* BoidCDO = Cast<ABoid>(BoidBlueprintClass->GetDefaultObject()))
            {
                if(const UStaticMeshComponent* VisualComponent = FindBoidVisualComponent(BoidCDO))
                {
                    Mesh = VisualComponent->GetStaticMesh();
                    MeshScale = VisualComponent->GetRelativeScale3D();
                    Material = VisualComponent->GetMaterial(0);
                    bFoundBoidVisual = true;
                }
            }
        }
    }

    if(!Mesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("BoidsSettings: no mesh available for the GPU compute boids."));
        return;
    }

    UE_LOG(LogTemp, Display,
        TEXT("BoidsSettings: GPU compute visual mesh '%s', material '%s', scale %s."),
        *GetNameSafe(Mesh),
        *GetNameSafe(Material),
        *MeshScale.ToString());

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

        InitialTransforms[Index] = FTransform(Velocity.Rotation(), Position, MeshScale);
    }

    GPUComputeMeshScale = MeshScale;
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
            ? FQuat::Identity
            : FRotationMatrix::MakeFromX(Direction).ToQuat();

        Transforms[Index] = FTransform(Rotation, Position, GPUComputeMeshScale);
    }

    GPUComputeVisualizer->UpdateInstances(Transforms);
}

void UBoidManager::DestroyAllCPUBoids()
{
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

    int32 BoidsAlive = Boids.Num();
    while(BoidsToSpawn > BoidsAlive)
    {
        const FVector RandomPosition = FMath::RandPointInBox(CachedWorldBounds);
        AActor* Spawned = World->SpawnActor<AActor>(
            BoidClassToSpawn, RandomPosition, FRotator::ZeroRotator, FActorSpawnParameters());
        if(!Spawned)
        {
            break;
        }
        ++BoidsAlive;
    }

    while(BoidsToSpawn < BoidsAlive && Boids.Num() > 0)
    {
        ABoid* Boid = Boids.Last().Get();
        Boids.Pop();
        if(Boid)
        {
            World->DestroyActor(Boid);
        }
        --BoidsAlive;
    }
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
    GPUBoidSystemAsset = Settings->GPUBoidSystem;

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

    if(WorkMode == EBoidsWorkMode::GPU)
    {
        StopGPUComputeSimulation();
        DestroyAllCPUBoids();

        // Reload only when the soft reference actually points at another system.
        UNiagaraSystem* LoadedSystem = GPUBoidSystemAsset.LoadSynchronous();
        if(LoadedSystem != GPUBoidSystem)
        {
            StopGPUSimulation();
            GPUBoidSystem = LoadedSystem;
        }

        if(!GPUBoidComponent)
        {
            StartGPUSimulation();
        }
        else
        {
            PushGPUSettings();
            const bool bNeedsReset = GPULastBoidCount != BoidsToSpawn
                || !GPULastBounds.Equals(CachedWorldBounds);
            if(bNeedsReset)
            {
                const FVector Origin = CachedWorldBounds.GetCenter();
                GPUBoidComponent->SetWorldLocation(Origin);
                GPUBoidComponent->SetSystemFixedBounds(
                    FBox(CachedWorldBounds.Min - Origin, CachedWorldBounds.Max - Origin));
                GPUBoidComponent->ResetSystem();
                GPULastBoidCount = BoidsToSpawn;
                GPULastBounds = CachedWorldBounds;
                bGPUParamsDirty = false;
            }
        }
    }
    else
    {
        StopGPUSimulation();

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
}
