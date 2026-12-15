#pragma once

#include "BoidsUnreal/BoidsSettings.h"
#include "CoreMinimal.h"
#include "FlatSpatialGrid.h"

/** Owns the CPU boid simulation state and work modes. */
struct FBoidsCPUSimulation
{
public:
    struct FParameters
    {
        FBox WorldBounds = FBox(ForceInit);
        FBox FallbackBounds = FBox(ForceInit);
        FVector WorldCenter = FVector::ZeroVector;
        float VMin = 0.f;
        float VMax = 0.f;
        float NeighbourDistanceCheck = 0.f;
        float SqrNeighbourDistanceCheck = 0.f;
        float SqrWorldEdgeBuffer = 0.f;
        float SeparationWeight = 1.f;
        float AlignmentWeight = 1.f;
        float CohesionWeight = 1.f;
        bool bHasWorldBoundaries = false;
    };

    void SetParameters(const FParameters& InParameters) { Parameters = InParameters; }

    void Step(EBoidsWorkMode Mode, float DeltaTime);
    void Resize(int32 TargetCount, const FBox& Bounds, float InVMin);
    void Reset();

    int32 Num() const { return CPUPositions.Num(); }
    const TArray<FVector>& GetPositions() const { return CPUPositions; }
    const TArray<FVector>& GetVelocities() const { return CPUVelocities; }
    const FFlatSpatialGrid& GetFlatGrid() const { return FlatGrid; }
    const TArray<TArray<int32>>& GetSpatialPartition() const { return SpatialPartition; }

private:
    struct FBoidGridState
    {
        FVector Position = FVector::ZeroVector;
        FVector Velocity = FVector::ZeroVector;
        int32 Index = INDEX_NONE;
    };

    FParameters Parameters;

    TArray<FVector> CPUPositions;
    TArray<FVector> CPUVelocities;
    TArray<TArray<int32>> SpatialPartition;

    FFlatSpatialGrid FlatGrid;
    TArray<FVector> FlatGridPositions;
    TArray<FVector> FlatGridVelocities;
    TArray<FBoidGridState> FlatGridSortedStates;
    TArray<FVector> FlatGridNewVelocities;

    FVector ApplyWorldBoundaries(const FVector& BoidLocation);
    FVector GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside);
    void MoveBoid(int32 Index, const FVector& Velocity, float DeltaTime);
    void ParallelWork(float DeltaTime);
    void ParallelWorkFlat(float DeltaTime);
    void SequentialWork(float DeltaTime);
    void SpatialParitionWork(float DeltaTime);
    void FlatGridWork(float DeltaTime);
    void FlatGridParallelWork(float DeltaTime);
    int32 PrepareFlatGrid();
    FVector ComputeFlatGridVelocity(int32 Slot) const;
    void IntegrateFlatGrid(int32 NumBoids, float DeltaTime);
};
