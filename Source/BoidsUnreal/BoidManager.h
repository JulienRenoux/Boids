#pragma once

#include "BoidsUnreal/BoidsSettings.h"
#include "BoidsGPUData.h"
#include "CoreMinimal.h"
#include "Math/MathFwd.h"
#include "Subsystems/WorldSubsystem.h"
#include "Boid.h"
#include "FlatSpatialGrid.h"

#include "BoidManager.generated.h"

class ABoidsGPUVisualizer;
class ABoidsWorld;
class FBoidsGPUSim;

struct FBoidsFrameStats
{
    double CPUBoidsMs = 0.0;
    double GPUBoidMs = 0.0;
    double GPUTotalMs = 0.0;
    double FrameMs = 0.0;
};

UCLASS(MinimalAPI)
class UBoidManager : public UTickableWorldSubsystem
{
    GENERATED_BODY()

    public:
    
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void OnWorldBeginPlay(UWorld& InWorld) override;
    void Tick(float DeltaTime) override;
    void Deinitialize() override;
    TStatId GetStatId() const override;

    void AddBoid(TObjectPtr<ABoid>);
    void RemoveBoid(TObjectPtr<ABoid>);

    const FBoidsFrameStats& GetLastFrameStats() const { return LastFrameStats; }

    bool ApplySimulationConfig(EBoidsWorkMode InMode, int32 InBoidCount);
    bool IsSimulationReady() const;

    private:
    struct FBoidGridState
    {
        FVector Position = FVector::ZeroVector;
        FVector Velocity = FVector::ZeroVector;
        int32 Index = INDEX_NONE;
    };

    FVector ApplyWorldBoundaries(const FVector& BoidLocation);
    FVector GetClosestPointOnBoxSurface(const FBox& Box, const FVector& Point, bool& bIsInside);
    void MoveBoid(int32 Index, const FVector& Velocity, float DeltaTime);

    void ParallelWork(float DeltaTime);
    void ParallelWorkFlat(float DeltaTime);
    void SequentialWork(float DeltaTime);
    void SpatialParitionWork(float DeltaTime);
    void FlatGridWork(float DeltaTime);
    void FlatGridParallelWork(float DeltaTime);
    void DrawGridDebug();

    void RefreshWorldBounds();
    void StartGPUComputeSimulation();
    void StopGPUComputeSimulation();
    void UpdateGPUComputeVisualizer();
    FBoidsSimParams BuildGPUComputeParams(float DeltaTime);
    void UpdateCPUVisualizer();
    void DestroyAllCPUBoids();
    void EnsureCPUBoidCount();

    int32 PrepareFlatGrid();
    FVector ComputeFlatGridVelocity(int32 Slot) const;
    void IntegrateFlatGrid(int32 NumBoids, float DeltaTime);

    TArray<TWeakObjectPtr<ABoid>>Boids;
    TArray<TArray<int32>>SpatialPartition;

    TArray<FVector> CPUPositions;
    TArray<FVector> CPUVelocities;

    FFlatSpatialGrid FlatGrid;
    TArray<FVector> FlatGridPositions;
    TArray<FVector> FlatGridVelocities;
    TArray<FBoidGridState> FlatGridSortedStates;
    TArray<FVector> FlatGridNewVelocities;

    FBox CachedWorldBounds = FBox(ForceInit);
    FVector CachedWorldCenter = FVector::ZeroVector;

    // Settings
    float VMin = 0.f;
    float VMax = 0.f;

    float NeighbourDistanceCheck = 0.f;
    float SqrNeighbourDistanceCheck = 0.f;

    TObjectPtr<ABoidsWorld> WorldBoundaries;

    float WorldEdgeBuffer = 0.f;
    float SqrWorldEdgeBuffer = 0.f;

    float SeparationWeight = 1.f;
    float AlignmentWeight = 1.f;
    float CohesionWeight = 1.f;

    int BoidsToSpawn = 50;
    TSubclassOf<ABoid> BoidClassToSpawn = ABoid::StaticClass();

    EBoidsWorkMode WorkMode = EBoidsWorkMode::Sequential;

    bool bShowSpatialPartition = false;

    UPROPERTY(Transient)
    TObjectPtr<UBoidsSettings> CachedSettings;

    // Hand-written RDG compute simulation (GPU mode).
    TSharedPtr<FBoidsGPUSim> GPUComputeSim;
    TArray<FBoidGPUData> GPUComputeStates;

    UPROPERTY(Transient)
    TObjectPtr<ABoidsGPUVisualizer> GPUComputeVisualizer;

    UPROPERTY(Transient)
    TObjectPtr<ABoidsGPUVisualizer> CPUVisualizer;

    FVector CPUMeshScale = FVector::OneVector;
    FQuat CPUMeshOrientation = FQuat::Identity;

    FVector GPUComputeMeshScale = FVector::OneVector;
    FQuat GPUComputeMeshOrientation = FQuat::Identity;
    double GPUComputeLastTimeMs = 0.0;
    int32 GPUComputeLastBoidCount = INDEX_NONE;
    FBox GPUComputeLastBounds = FBox(ForceInit);
    uint32 GPUComputeFrameIndex = 0;

    struct FBenchmarkCase
    {
        int32 ModeIndex = 0;
        int32 BoidCount = 0;
        FString ModeName;
    };

    void StartBenchmarkIfRequested();
    void BeginNextBenchmarkCase();
    void TickBenchmark();

    bool bBenchmarkActive = false;
    bool bBenchmarkComplete = false;
    bool bBenchmarkMeasuring = false;
    int32 BenchmarkCaseIndex = -1;
    int32 BenchmarkWarmupFrames = 0;
    int32 BenchmarkSampleFrames = 0;
    double BenchmarkCaseStartTime = 0.0;
    double BenchmarkSampleStartTime = 0.0;
    double BenchmarkLastFrameTime = 0.0;
    double BenchmarkSumCPUBoidsMs = 0.0;
    double BenchmarkSumGPUBoidMs = 0.0;
    double BenchmarkSumGPUTotalMs = 0.0;
    double BenchmarkSumFrameMs = 0.0;
    FBoidsFrameStats LastFrameStats;
    double LastFrameStatsTimeSeconds = 0.0;
    TArray<FBenchmarkCase> BenchmarkCases;
    TArray<FString> BenchmarkCsvRows;
    FString BenchmarkOutputPath;

    void ApplySettings(UBoidsSettings* Settings);
};
