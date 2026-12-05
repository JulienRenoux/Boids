#include "BoidManager.h"

#include "Async/ParallelFor.h"
#include "BoidsWorld.h"
#include "BoidsSettings.h"
#include "Components/BrushComponent.h"
#include "Containers/Array.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "Math/Color.h"
#include "Math/MathFwd.h"
#include "Math/Vector.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/WeakObjectPtrTemplates.h"

DECLARE_STATS_GROUP(TEXT("BoidsStats"), STATGROUP_Boids, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("BoidManagerTick"), STAT_BoidManagerTick, STATGROUP_Boids);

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
        Settings->OnSaved.AddUObject(this, &UBoidManager::ApplySettings);
        ApplySettings(Settings);
    }
    Super::OnWorldBeginPlay(InWorld);
}

void UBoidManager::Deinitialize()
{
    Super::Deinitialize();
}

void UBoidManager::Tick(float DeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_BoidManagerTick);

    Super::Tick(DeltaTime);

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
        case EBoidsWorkMode::Sequential:
        default:
            SequentialWork(DeltaTime);
            break;
    }

    FBoxSphereBounds Bounds = WorldBoundaries->GetBrushComponent()->Bounds;
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(NeighbourDistanceCheck));
    int32 GridSize = FMath::Max(1, FMath::CeilToInt32((2 * Bounds.BoxExtent.GetMax()) / CellSize));
    if(bShowSpatialPartition)
    {
        for(int32 i = 0; i < SpatialPartition.Num(); ++i)
        {
            int32 Y = i / (GridSize * GridSize);
            int32 X = (i / GridSize) % GridSize;
            int32 Z = i  % GridSize;
            FVector Center = FVector(X + 0.5, Y + 0.5, Z + 0.5) * CellSize;
            Center += Bounds.GetBox().Min;
            FColor Color = SpatialPartition[i].IsEmpty() ? FColor::Red : FColor::Green;
            DrawDebugBox(GetWorld(), Center, FVector(CellSize * 0.5f),
            Color, false, -1.f);
        }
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


FVector UBoidManager::ApplyWorldBoundaries(ABoid* InBoid)
{
    FVector CourseCorrection = FVector::ZeroVector;

    FVector BoidLocation = InBoid->GetActorLocation();
    FVector WorldCenter = WorldBoundaries->GetActorLocation();
    FBox BoundingBox = WorldBoundaries->GetComponentsBoundingBox();
    bool bIsInside;
    FVector ClosestPointToBoid = GetClosestPointOnBoxSurface(BoundingBox, BoidLocation, bIsInside);

    FVector BoidDistanceToWorldEdge = BoidLocation - ClosestPointToBoid;
    float DistanceToWorldEdgeDistance = BoidDistanceToWorldEdge.SquaredLength();
    if(DistanceToWorldEdgeDistance < SqrWorldEdgeBuffer || !bIsInside)
    {
        FVector TowardWorldCenter = WorldCenter - BoidLocation;
        TowardWorldCenter.Normalize();
        if(FMath::IsNearlyZero(ReturnToCenterSpreadDeg) == false)
        {
            TowardWorldCenter = FMath::VRandCone(TowardWorldCenter, FMath::DegreesToRadians(ReturnToCenterSpreadDeg));
        }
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
            FVector V = NewVelocities[i];
            Boid->AddActorWorldOffset(V * DeltaTime);
            Boid->SetActorRotation(V.Rotation());
            Boid->CustomVelocity = V;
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
            FVector V = NewVelocities[i];
            Boid->AddActorWorldOffset(V * DeltaTime);
            Boid->SetActorRotation(V.Rotation());
            Boid->CustomVelocity = V;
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

        Boid->AddActorWorldOffset(NewVelocity * DeltaTime);
        Boid->SetActorRotation(NewVelocity.Rotation());
        Boid->CustomVelocity = NewVelocity;
    }
}

// bad cache locally + memory churn
void UBoidManager::SpatialParitionWork(float DeltaTime)
{
    FBoxSphereBounds Bounds = WorldBoundaries->GetBrushComponent()->Bounds;
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(NeighbourDistanceCheck));
    int32 GridSize = FMath::Max(1, FMath::CeilToInt32((2 * Bounds.BoxExtent.GetMax()) / CellSize));

    SpatialPartition.Empty(); // favor move for Empty + SetNum for less churn
    SpatialPartition.SetNum(GridSize * GridSize * GridSize);
    for(TWeakObjectPtr<ABoid> Boid : Boids)
    {
        ABoid* BoidPtr = Boid.Get();
        if(!BoidPtr)
        {
            continue;
        }

        int32 Y = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Y - Bounds.GetBox().Min.Y) / CellSize), 0, GridSize - 1);
        int32 X = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().X - Bounds.GetBox().Min.X) / CellSize), 0, GridSize - 1);
        int32 Z = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Z - Bounds.GetBox().Min.Z) / CellSize), 0, GridSize - 1);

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

        int32 Y = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Y - Bounds.GetBox().Min.Y) / CellSize), 0, GridSize - 1);
        int32 X = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().X - Bounds.GetBox().Min.X) / CellSize), 0, GridSize - 1);
        int32 Z = FMath::Clamp((FMath::FloorToInt32(Boid->GetActorLocation().Z - Bounds.GetBox().Min.Z) / CellSize), 0, GridSize - 1);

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

        Boid->AddActorWorldOffset(NewVelocity * DeltaTime);
        Boid->SetActorRotation(NewVelocity.Rotation());
        Boid->CustomVelocity = NewVelocity;
    }
}

void UBoidManager::ApplySettings(UBoidsSettings* Settings)
{
    if(!Settings)
    {
        return;
    }

    VMin = Settings->VMin;
    VMax = Settings->VMax;

    // Squared distance is cheaper than distance
    NeighbourDistanceCheck = Settings->NeighbourDistanceCheck;
    SqrNeighbourDistanceCheck = Settings->NeighbourDistanceCheck * Settings->NeighbourDistanceCheck;

    WorldBoundaries = Settings->WorldBoundaries.LoadSynchronous();
    SqrWorldEdgeBuffer = Settings->WorldEdgeBuffer * Settings->WorldEdgeBuffer;
    ReturnToCenterSpreadDeg = Settings->ReturnToCenterSpreadDeg;

    SeparationWeight = Settings->SeparationWeight;
    AlignmentWeight = Settings-> AlignmentWeight;
    CohesionWeight = Settings->CohesionWeight;

    BoidsToSpawn = Settings->BoidsToSpawn;
    BoidClassToSpawn = Settings->BoidClassToSpawn;

    int32 BoidsAlive = Boids.Num();
    while(BoidsToSpawn > BoidsAlive)
    {
        FVector RandomPosition = FMath::RandPointInBox(WorldBoundaries->GetBrushComponent()->Bounds.GetBox());
        GetWorld()->SpawnActor<AActor>(BoidClassToSpawn, RandomPosition, FRotator::ZeroRotator, FActorSpawnParameters());
        ++BoidsAlive;
    }

    while(BoidsToSpawn < BoidsAlive)
    {
        GetWorld()->DestroyActor(Boids[BoidsAlive - 1].Get());
        --BoidsAlive;
    }

    WorkMode = Settings->WorkMode;

    bShowSpatialPartition = Settings->bShowSpatialPartition;
}
