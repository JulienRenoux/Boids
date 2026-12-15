#include "BoidsCPUSimulation.h"

#include "Async/ParallelFor.h"
#include "Stats/Stats.h"

DECLARE_STATS_GROUP(TEXT("BoidsDetail"), STATGROUP_BoidsDetail, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("FlatGridWork"), STAT_FlatGridWork, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelWork"), STAT_FlatGridParallelWork, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridBuild"), STAT_FlatGridBuild, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridSort"), STAT_FlatGridSort, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridForce"), STAT_FlatGridForce, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridParallelForce"), STAT_FlatGridParallelForce, STATGROUP_BoidsDetail);
DECLARE_CYCLE_STAT(TEXT("FlatGridIntegrate"), STAT_FlatGridIntegrate, STATGROUP_BoidsDetail);

void FBoidsCPUSimulation::Step(EBoidsWorkMode Mode, float DeltaTime)
{
    switch(Mode)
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
}

void FBoidsCPUSimulation::Resize(int32 TargetCount, const FBox& Bounds, float InVMin)
{
    const int32 PreviousCount = CPUPositions.Num();
    CPUPositions.SetNum(TargetCount);
    CPUVelocities.SetNum(TargetCount);

    for(int32 Index = PreviousCount; Index < TargetCount; ++Index)
    {
        CPUPositions[Index] = FMath::RandPointInBox(Bounds);
        CPUVelocities[Index] = FMath::VRand() * InVMin;
    }
}

void FBoidsCPUSimulation::Reset()
{
    CPUPositions.Reset();
    CPUVelocities.Reset();
    SpatialPartition.Reset();
    FlatGridPositions.Reset();
    FlatGridVelocities.Reset();
    FlatGridSortedStates.Reset();
    FlatGridNewVelocities.Reset();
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

FVector FBoidsCPUSimulation::ApplyWorldBoundaries(const FVector& BoidLocation)
{
    FVector CourseCorrection = FVector::ZeroVector;

    const FVector& WorldCenter = Parameters.WorldCenter;
    const FBox& BoundingBox = Parameters.WorldBounds;
    bool bIsInside;
    FVector ClosestPointToBoid = GetClosestPointOnBoxSurface(BoundingBox, BoidLocation, bIsInside);

    FVector BoidDistanceToWorldEdge = BoidLocation - ClosestPointToBoid;
    float DistanceToWorldEdgeDistance = BoidDistanceToWorldEdge.SquaredLength();
    if(DistanceToWorldEdgeDistance < Parameters.SqrWorldEdgeBuffer || !bIsInside)
    {
        FVector TowardWorldCenter = WorldCenter - BoidLocation;
        TowardWorldCenter.Normalize();
        if(bIsInside)
        {
            CourseCorrection = TowardWorldCenter * Parameters.SqrWorldEdgeBuffer / DistanceToWorldEdgeDistance;
        }
        else 
        {
            CourseCorrection =  TowardWorldCenter * Parameters.VMax;
        }
    }

    return CourseCorrection;
}

FVector FBoidsCPUSimulation::GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside)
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

void FBoidsCPUSimulation::MoveBoid(int32 Index, const FVector& Velocity, float DeltaTime)
{
    if(!CPUPositions.IsValidIndex(Index) || !CPUVelocities.IsValidIndex(Index))
    {
        return;
    }

    CPUPositions[Index] += Velocity * DeltaTime;
    CPUVelocities[Index] = Velocity;
}

void FBoidsCPUSimulation::ParallelWork(float DeltaTime)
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
            if(VectorLenght > Parameters.SqrNeighbourDistanceCheck)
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
        + Parameters.SeparationWeight * SeparationVector
        + Parameters.AlignmentWeight * AlignmentVector
        + Parameters.CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, Parameters.VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(Parameters.VMin, Parameters.VMax);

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

void FBoidsCPUSimulation::ParallelWorkFlat(float DeltaTime)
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
            if(VectorLength > Parameters.SqrNeighbourDistanceCheck)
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
        + Parameters.SeparationWeight * SeparationVector
        + Parameters.AlignmentWeight * AlignmentVector
        + Parameters.CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, Parameters.VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocities[i] = NewVelocity.GetClampedToSize(Parameters.VMin, Parameters.VMax);
    });

    for(int32 i = 0; i < NewVelocities.Num(); ++i)
    {
        MoveBoid(i, NewVelocities[i], DeltaTime);
    }
}

void FBoidsCPUSimulation::SequentialWork(float DeltaTime)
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
            if(VectorLenght > Parameters.SqrNeighbourDistanceCheck)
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
        + Parameters.SeparationWeight * SeparationVector
        + Parameters.AlignmentWeight * AlignmentVector
        + Parameters.CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, Parameters.VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(Parameters.VMin, Parameters.VMax);

        MoveBoid(Index, NewVelocity, DeltaTime);
    }
}

// bad cache locally + memory churn
void FBoidsCPUSimulation::SpatialParitionWork(float DeltaTime)
{
    const FBox Bounds = Parameters.WorldBounds.IsValid ? Parameters.WorldBounds : Parameters.FallbackBounds;
    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(Parameters.NeighbourDistanceCheck));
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
                if(VectorLenght > Parameters.SqrNeighbourDistanceCheck)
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
        + Parameters.SeparationWeight * SeparationVector
        + Parameters.AlignmentWeight * AlignmentVector
        + Parameters.CohesionWeight * CohesionVector;

        //Random initial Boid velocity
        if(NewVelocity.IsNearlyZero())
        {
            NewVelocity = ComputeRandomFallbackVelocity(BoidVelocity, Parameters.VMin);
        }

        NewVelocity += ApplyWorldBoundaries(BoidLocation);
        NewVelocity = NewVelocity.GetClampedToSize(Parameters.VMin, Parameters.VMax);

        MoveBoid(Index, NewVelocity, DeltaTime);
    }
}

int32 FBoidsCPUSimulation::PrepareFlatGrid()
{
    if(!Parameters.bHasWorldBoundaries || CPUPositions.Num() == 0 ||
        !FMath::IsFinite(Parameters.NeighbourDistanceCheck) || Parameters.NeighbourDistanceCheck <= 0.f)
    {
        return 0;
    }

    const FBox Bounds = Parameters.WorldBounds.IsValid ? Parameters.WorldBounds : Parameters.FallbackBounds;
    if(!Bounds.IsValid)
    {
        return 0;
    }

    const int32 CellSize = FMath::Max(1, FMath::CeilToInt32(Parameters.NeighbourDistanceCheck));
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

FVector FBoidsCPUSimulation::ComputeFlatGridVelocity(int32 Slot) const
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
        if(VectorLength > Parameters.SqrNeighbourDistanceCheck)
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
        + Parameters.SeparationWeight * Accumulator.Separation
        + Parameters.AlignmentWeight * AlignmentVector
        + Parameters.CohesionWeight * CohesionVector;
}

void FBoidsCPUSimulation::IntegrateFlatGrid(int32 NumBoids, float DeltaTime)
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
            NewVelocity = ComputeRandomFallbackVelocity(State.Velocity, Parameters.VMin);
        }

        NewVelocity += ApplyWorldBoundaries(CPUPositions[BoidIndex]);
        NewVelocity = NewVelocity.GetClampedToSize(Parameters.VMin, Parameters.VMax);

        MoveBoid(BoidIndex, NewVelocity, DeltaTime);
    }
}

void FBoidsCPUSimulation::FlatGridWork(float DeltaTime)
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

void FBoidsCPUSimulation::FlatGridParallelWork(float DeltaTime)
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
